/*
 * The background job (one at a time) and installing an image into a slot.
 *
 * An install first downloads the whole image into PSRAM and checks its size, SHA-256 and
 * header there: a download that fails leaves the slot, and the app in it, as it was. Only
 * then is the slot written, from PSRAM through a small buffer in internal RAM. When PSRAM
 * cannot hold the image, it is written into the slot while it downloads, as before; a
 * failed download then leaves the slot empty. See docs/spec/app-manager.md (Install).
 */
#include "app_slots_internal.h"

#include <esp_app_format.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_timer.h>
#include <mbedtls/sha256.h>
#include <mooncake_log.h>
#include <sdkconfig.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace app_slots {
namespace detail {
namespace {

std::mutex _job_mutex;
JobState _job;

}  // namespace

/* ------------------------------------------------------------------ Jobs ---- */
void set_job(JobState::Status status, const std::string& message)
{
    JobState::Kind kind;
    {
        std::lock_guard<std::mutex> lock(_job_mutex);
        _job.status  = status;
        _job.message = message;
        kind         = _job.kind;
    }
    if (status == JobState::Failed) {
        mclog::tagError(Tag, "{} failed: {}", kind == JobState::Catalog ? "app list" : "install", message);
    }
}

void fail_job(JobState::Kind kind, const std::string& message)
{
    std::lock_guard<std::mutex> lock(_job_mutex);
    if (_job.status == JobState::Running) {
        return;  // the running job keeps its state; the caller shows it as busy
    }
    _job         = JobState();
    _job.kind    = kind;
    _job.status  = JobState::Failed;
    _job.message = message;
}

bool is_installing(int slot)
{
    std::lock_guard<std::mutex> lock(_job_mutex);
    return _job.status == JobState::Running && _job.kind == JobState::Install && _job.slot == slot;
}

bool start_job(JobState::Kind kind, int slot, uint32_t total, TaskFunction_t fn, void* arg, const char* message)
{
    {
        std::lock_guard<std::mutex> lock(_job_mutex);
        if (_job.status == JobState::Running) {
            return false;
        }
        _job         = JobState();
        _job.kind    = kind;
        _job.status  = JobState::Running;
        _job.slot    = slot;
        _job.total   = total;
        _job.message = message;
    }
    // Internal RAM stack: the task writes flash, which turns the PSRAM cache off. 16 KB
    // for the TLS handshake and the signature check.
    if (xTaskCreate(fn, "app_slots_job", 16 * 1024, arg, 4, nullptr) != pdPASS) {
        set_job(JobState::Failed, "Out of memory");
        return false;
    }
    return true;
}

namespace {

/* Starts a step of an install; its byte count starts again at 0. */
void set_step(JobState::Step step, const std::string& message)
{
    std::lock_guard<std::mutex> lock(_job_mutex);
    _job.step    = step;
    _job.message = message;
    _job.done    = 0;
}

void set_progress(uint32_t done)
{
    std::lock_guard<std::mutex> lock(_job_mutex);
    _job.done = done;
}

/* -------------------------------------------------------------- Helpers ---- */
// Job arguments, owned by the job task while it runs.
struct InstallArgs {
    int slot = 0;
    SlotMeta meta;
};

constexpr size_t _psram_piece_size = 64 * 1024;
// PSRAM left for the rest of the menu (screens, Wi-Fi, TLS) while an image is held.
constexpr size_t _psram_reserve = 512 * 1024;

/* The whole image in PSRAM, in 64 KB pieces: a block of several MB in one piece may not
 * be free even when that much PSRAM is. Freed when it goes out of scope. */
class PsramImage {
public:
    PsramImage() = default;
    ~PsramImage()
    {
        release();
    }
    PsramImage(const PsramImage&)            = delete;
    PsramImage& operator=(const PsramImage&) = delete;

    /* All the pieces for `size` bytes, or none (false). */
    bool allocate(uint32_t size)
    {
        release();
        if (size == 0 || heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < size + _psram_reserve) {
            return false;
        }
        _pieces.reserve((size + _psram_piece_size - 1) / _psram_piece_size);
        for (uint32_t offset = 0; offset < size; offset += _psram_piece_size) {
            size_t len = std::min<size_t>(_psram_piece_size, size - offset);
            auto* piece = static_cast<uint8_t*>(heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            if (piece == nullptr) {
                release();
                return false;
            }
            _pieces.push_back(piece);
        }
        _size = size;
        return true;
    }

    void release()
    {
        for (uint8_t* piece : _pieces) {
            heap_caps_free(piece);
        }
        _pieces.clear();
        _pieces.shrink_to_fit();
        _size = 0;
    }

    /* Copies `len` bytes to / from `offset`; offset + len must not pass the end. */
    void copyIn(uint32_t offset, const uint8_t* data, size_t len)
    {
        while (len > 0) {
            size_t at = offset % _psram_piece_size;
            size_t n  = std::min(len, _psram_piece_size - at);
            std::memcpy(_pieces[offset / _psram_piece_size] + at, data, n);
            offset += n;
            data += n;
            len -= n;
        }
    }

    void copyOut(uint32_t offset, uint8_t* out, size_t len) const
    {
        while (len > 0) {
            size_t at = offset % _psram_piece_size;
            size_t n  = std::min(len, _psram_piece_size - at);
            std::memcpy(out, _pieces[offset / _psram_piece_size] + at, n);
            offset += n;
            out += n;
            len -= n;
        }
    }

    uint32_t size() const
    {
        return _size;
    }

private:
    std::vector<uint8_t*> _pieces;
    uint32_t _size = 0;
};

/* SHA-256 of what passes through, freed when it goes out of scope. */
class Sha256 {
public:
    Sha256()
    {
        mbedtls_sha256_init(&_ctx);
        mbedtls_sha256_starts(&_ctx, 0);
    }
    ~Sha256()
    {
        mbedtls_sha256_free(&_ctx);
    }
    Sha256(const Sha256&)            = delete;
    Sha256& operator=(const Sha256&) = delete;

    void update(const uint8_t* data, size_t len)
    {
        mbedtls_sha256_update(&_ctx, data, len);
    }

    std::string hex()
    {
        uint8_t hash[32];
        mbedtls_sha256_finish(&_ctx, hash);
        return to_hex(hash, sizeof(hash));
    }

private:
    mbedtls_sha256_context _ctx;
};

struct HeapCapsFree {
    void operator()(uint8_t* p) const
    {
        heap_caps_free(p);
    }
};
using InternalBuffer = std::unique_ptr<uint8_t, HeapCapsFree>;

/* Logs the pace at 256 KB, then every MB. */
class PaceLog {
public:
    explicit PaceLog(const char* what) : _what(what), _started(esp_timer_get_time())
    {
    }

    void at(uint32_t bytes)
    {
        if (bytes >= _next) {
            mclog::tagInfo(Tag, "{} {} KB after {} ms", _what, bytes / 1024, elapsedMs());
            _next = _next < 1024 * 1024 ? 1024 * 1024 : _next + 1024 * 1024;
        }
    }

    int64_t elapsedMs() const
    {
        return std::max<int64_t>(1, (esp_timer_get_time() - _started) / 1000);
    }

private:
    const char* _what;
    int64_t _started;
    uint32_t _next = 256 * 1024;
};

/* -------------------------------------------------------------- Failures ---- */
/* Failed before anything in the slot changed: the app in it, if any, is still there. */
void fail_kept(const Slot& slot, const std::string& message)
{
    if (slot.hasImage) {
        set_job(JobState::Failed, message + ". The app already in the slot (" + slot.displayName() + ") was kept.");
    } else {
        set_job(JobState::Failed, message);
    }
}

/* Failed after the slot was opened for writing. */
void fail_install(const esp_partition_t* partition, esp_ota_handle_t* ota, const std::string& message)
{
    if (ota != nullptr) {
        esp_ota_abort(*ota);
    }
    // A partly written image would still show a valid header: wipe it. The old app is
    // gone by now too, so say so.
    esp_partition_erase_range(partition, 0, 0x1000);
    set_job(JobState::Failed, message + ". The slot is now empty.");
}

/* The start of an ESP-IDF app image for this chip. esp_ota_end() checks the rest. */
bool check_image_header(const PsramImage& image, std::string& error)
{
    esp_image_header_t header;
    if (image.size() < sizeof(header)) {
        error = "The download is too small to be an app";
        return false;
    }
    image.copyOut(0, reinterpret_cast<uint8_t*>(&header), sizeof(header));
    if (header.magic != ESP_IMAGE_HEADER_MAGIC) {
        error = "The download is not an ESP32 app image";
        return false;
    }
    if (header.chip_id != CONFIG_IDF_FIRMWARE_CHIP_ID) {
        error = "The app is built for another chip";
        return false;
    }
    return true;
}

void install_done(const Slot& slot, const SlotMeta& meta, const PaceLog& pace)
{
    // The app itself is complete, so a record that cannot be saved is no failed install. The
    // next catalog that is read records it (match_unknown_slots) once NVS has room.
    if (save_meta(slot.label, meta) != ESP_OK) {
        std::lock_guard<std::mutex> lock(_job_mutex);
        _job.warning = "The app is ready, but its name and version could not be saved: the settings storage (NVS) "
                       "may be full. Reload list tries again.";
    }
    int64_t ms = pace.elapsedMs();
    mclog::tagInfo(Tag, "installed {} {} in {} ({} ms, {} KB/s)", meta.id, meta.version, slot.label, ms,
                   static_cast<uint64_t>(meta.size) * 1000 / 1024 / ms);
    set_job(JobState::Done, "Installed in " + slot.label);
}

/* ------------------------------------------------------- PSRAM staging ---- */
/* Downloads the image into `image` and checks it. Nothing in the slot changes. */
bool download_to_psram(esp_http_client_handle_t client, const SlotMeta& meta, PsramImage& image, uint8_t* buf,
                       std::string& error)
{
    set_step(JobState::Downloading, "Downloading");
    PaceLog pace("downloaded");
    Sha256 sha;
    uint32_t received = 0;
    int chunks        = 0;
    while (received < meta.size) {
        int n = esp_http_client_read(client, reinterpret_cast<char*>(buf), ChunkSize);
        if (n <= 0) {
            break;
        }
        if (received + n > meta.size) {
            error = "The store sent more than its catalog says";
            return false;
        }
        // The hash is taken from internal RAM, before the copy into PSRAM.
        sha.update(buf, n);
        image.copyIn(received, buf, n);
        received += n;
        set_progress(received);
        pace.at(received);
        if (++chunks % 16 == 0) {
            vTaskDelay(1);  // let the idle task run (task watchdog)
        }
    }
    if (received != meta.size) {
        error = "Download stopped at " + std::to_string(received / 1024) + " KB";
        return false;
    }
    if (sha.hex() != meta.sha256) {
        error = "SHA-256 does not match the store's";
        return false;
    }
    if (!check_image_header(image, error)) {
        return false;
    }
    mclog::tagInfo(Tag, "downloaded and checked {} KB in {} ms", received / 1024, pace.elapsedMs());
    return true;
}

/* Writes a checked image from PSRAM into the slot. */
void write_from_psram(const Slot& slot, const SlotMeta& meta, PsramImage& image, uint8_t* buf, const PaceLog& total)
{
    set_step(JobState::Writing, "Writing " + slot.label);
    // With sequential writes esp_ota_begin() erases nothing (each sector is erased as it
    // is written), so if it fails the old app and its record are still intact.
    esp_ota_handle_t ota = 0;
    esp_err_t err        = esp_ota_begin(slot.partition, OTA_WITH_SEQUENTIAL_WRITES, &ota);
    if (err != ESP_OK) {
        fail_kept(slot, std::string("Cannot open the slot (") + esp_err_to_name(err) + ")");
        return;
    }
    // From here on the old program is overwritten. Forget its record first, so that
    // a power cut midway does not leave the slot labelled as the old app.
    if ((err = erase_meta(slot.label)) != ESP_OK) {
        esp_ota_abort(ota);
        fail_kept(slot, std::string("Cannot clear the slot's record (") + esp_err_to_name(err) + ")");
        return;
    }

    PaceLog pace("wrote");
    Sha256 check;  // of the bytes handed to the flash, against a PSRAM fault
    uint32_t written = 0;
    int chunks       = 0;
    while (written < meta.size) {
        size_t n = std::min<size_t>(ChunkSize, meta.size - written);
        // Writing flash turns the PSRAM cache off, so the flash gets a copy in internal RAM.
        image.copyOut(written, buf, n);
        check.update(buf, n);
        err = esp_ota_write(ota, buf, n);
        if (err != ESP_OK) {
            break;
        }
        written += n;
        set_progress(written);
        pace.at(written);
        if (++chunks % 16 == 0) {
            vTaskDelay(1);
        }
    }
    image.release();

    if (err != ESP_OK) {
        fail_install(slot.partition, &ota, std::string("Flash write failed (") + esp_err_to_name(err) + ")");
    } else if (check.hex() != meta.sha256) {
        fail_install(slot.partition, &ota, "The image changed in memory before it was written");
    } else if ((err = esp_ota_end(ota)) != ESP_OK) {
        // esp_ota_end() checks the image; the handle is freed either way.
        fail_install(slot.partition, nullptr, std::string("The image is not valid (") + esp_err_to_name(err) + ")");
    } else {
        mclog::tagInfo(Tag, "wrote {} KB into {} in {} ms", written / 1024, slot.label, pace.elapsedMs());
        install_done(slot, meta, total);
    }
}

/* ------------------------------------------------------------ Streaming ---- */
/* Without PSRAM for the image: written into the slot while it downloads, checked at the end. */
void stream_into_slot(esp_http_client_handle_t client, const Slot& slot, const SlotMeta& meta, uint8_t* buf,
                      const PaceLog& total)
{
    set_step(JobState::Writing, "Writing " + slot.label);
    esp_ota_handle_t ota = 0;
    esp_err_t err        = esp_ota_begin(slot.partition, OTA_WITH_SEQUENTIAL_WRITES, &ota);
    if (err != ESP_OK) {
        fail_kept(slot, std::string("Cannot open the slot (") + esp_err_to_name(err) + ")");  // nothing written yet
        return;
    }
    if ((err = erase_meta(slot.label)) != ESP_OK) {
        esp_ota_abort(ota);
        fail_kept(slot, std::string("Cannot clear the slot's record (") + esp_err_to_name(err) + ")");
        return;
    }

    PaceLog pace("downloaded");
    Sha256 sha;
    uint32_t received = 0;
    bool read_failed  = false;
    int chunks        = 0;
    while (received < meta.size) {
        int n = esp_http_client_read(client, reinterpret_cast<char*>(buf), ChunkSize);
        if (n <= 0 || received + n > meta.size) {
            read_failed = true;
            break;
        }
        err = esp_ota_write(ota, buf, n);
        if (err != ESP_OK) {
            break;
        }
        sha.update(buf, n);
        received += n;
        set_progress(received);
        pace.at(received);
        if (++chunks % 16 == 0) {
            vTaskDelay(1);  // let the idle task run (task watchdog)
        }
    }

    if (err != ESP_OK) {
        fail_install(slot.partition, &ota, std::string("Flash write failed (") + esp_err_to_name(err) + ")");
    } else if (read_failed || received != meta.size) {
        fail_install(slot.partition, &ota, "Download stopped at " + std::to_string(received / 1024) + " KB");
    } else if (sha.hex() != meta.sha256) {
        fail_install(slot.partition, &ota, "SHA-256 does not match the store's");
    } else if ((err = esp_ota_end(ota)) != ESP_OK) {
        fail_install(slot.partition, nullptr, std::string("The image is not valid (") + esp_err_to_name(err) + ")");
    } else {
        install_done(slot, meta, total);
    }
}

/* ---------------------------------------------------------------- Install ---- */
void run_install_job(const InstallArgs& args)
{
    Slot slot;
    if (!get(args.slot, slot)) {
        set_job(JobState::Failed, "No such slot");
        return;
    }
    const SlotMeta& meta = args.meta;
    if (meta.size == 0) {
        fail_kept(slot, "The store's catalog gives no size for this version");
        return;
    }
    if (meta.size > slot.capacity) {
        fail_kept(slot, "The app does not fit in this slot");
        return;
    }

    int64_t length = 0;
    int status     = 0;
    std::string error;
    Store store = current_store();
    HttpClient client(open_get(store, join_url(store, meta.url), length, status, error));
    if (!client) {
        fail_kept(slot, error);
        return;
    }
    if (status != 200) {
        fail_kept(slot, http_error(client.get(), status));
        return;
    }
    // No Content-Length (chunked): the byte count and the SHA-256 below still decide.
    if (length != 0 && length != static_cast<int64_t>(meta.size)) {
        fail_kept(slot, "The store sent a different size than its catalog");
        return;
    }
    InternalBuffer buf(static_cast<uint8_t*>(heap_caps_malloc(ChunkSize, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
    if (!buf) {
        fail_kept(slot, "Out of memory");
        return;
    }

    PaceLog total("total");
    PsramImage image;
    if (image.allocate(meta.size)) {
        mclog::tagInfo(Tag, "downloading {} {} ({} KB) into {} (staged in PSRAM)", meta.id, meta.version,
                       meta.size / 1024, slot.label);
        bool ok = download_to_psram(client.get(), meta, image, buf.get(), error);
        client.reset();  // the store is not needed while the slot is written
        if (!ok) {
            image.release();
            fail_kept(slot, error);
            return;
        }
        write_from_psram(slot, meta, image, buf.get(), total);
        return;
    }

    mclog::tagWarn(Tag, "no {} KB of PSRAM for the image (largest free block {} KB, {} KB free): streaming it",
                   meta.size / 1024, heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024,
                   heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
    mclog::tagInfo(Tag, "downloading {} {} ({} KB) into {}", meta.id, meta.version, meta.size / 1024, slot.label);
    stream_into_slot(client.get(), slot, meta, buf.get(), total);
}

/* A task never returns, and vTaskDelete() does not run destructors: the work of a job is
 * in a function of its own, so that its strings, buffers and PSRAM are freed before the
 * task ends. */
void install_task(void* arg)
{
    {
        std::unique_ptr<InstallArgs> args(static_cast<InstallArgs*>(arg));
        run_install_job(*args);
    }
    vTaskDelete(nullptr);
}

bool start_install(int slot, SlotMeta meta)
{
    uint32_t size = meta.size;
    auto args     = std::make_unique<InstallArgs>();
    args->slot    = slot;
    args->meta    = std::move(meta);
    if (!start_job(JobState::Install, slot, size, install_task, args.get(), "Connecting")) {
        return false;
    }
    args.release();  // the task owns it now
    return true;
}

}  // namespace
}  // namespace detail

/* --------------------------------------------------------------- Public ---- */
bool startInstallJob(int slot, const CatalogApp& app, const CatalogVersion& version)
{
    return detail::start_install(
        slot, SlotMeta{app.id, app.name, version.version, app.icon, version.url, version.sha256, version.size,
                       app.entries});
}

bool startReinstallJob(int slot)
{
    Slot s;
    if (!get(slot, s) || !s.hasMeta || s.meta.url.empty()) {
        return false;
    }
    return detail::start_install(slot, s.meta);
}

JobState jobState()
{
    std::lock_guard<std::mutex> lock(detail::_job_mutex);
    return detail::_job;
}

void clearJob()
{
    std::lock_guard<std::mutex> lock(detail::_job_mutex);
    if (detail::_job.status != JobState::Running) {
        detail::_job = JobState();
    }
}

}  // namespace app_slots
