#include "settings.h"

#include <esp_log.h>
#include <nvs_flash.h>

#define TAG "Settings"

Settings::Settings(const std::string& ns, bool read_write) : ns_(ns), read_write_(read_write)
{
    open_result_ = nvs_open(ns.c_str(), read_write_ ? NVS_READWRITE : NVS_READONLY, &nvs_handle_);
    if (open_result_ != ESP_OK && open_result_ != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "Failed to open namespace %s: %s", ns_.c_str(), esp_err_to_name(open_result_));
    }
}

Settings::~Settings()
{
    if (nvs_handle_ != 0) {
        if (read_write_ && dirty_) {
            const esp_err_t ret = nvs_commit(nvs_handle_);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "Failed to commit namespace %s: %s", ns_.c_str(), esp_err_to_name(ret));
            }
        }
        nvs_close(nvs_handle_);
    }
}

esp_err_t Settings::CheckWritable() const
{
    if (nvs_handle_ == 0) {
        return open_result_;  // logged by the constructor
    }
    if (!read_write_) {
        ESP_LOGW(TAG, "Namespace %s is not open for writing", ns_.c_str());
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t Settings::Written(const std::string& key, esp_err_t ret)
{
    if (ret == ESP_OK) {
        dirty_ = true;
    } else {
        ESP_LOGE(TAG, "Failed to write %s/%s: %s", ns_.c_str(), key.c_str(), esp_err_to_name(ret));
    }
    return ret;
}

std::string Settings::GetString(const std::string& key, const std::string& default_value)
{
    if (nvs_handle_ == 0) {
        return default_value;
    }

    size_t length = 0;
    if (nvs_get_str(nvs_handle_, key.c_str(), nullptr, &length) != ESP_OK) {
        return default_value;
    }

    std::string value;
    value.resize(length);
    if (nvs_get_str(nvs_handle_, key.c_str(), value.data(), &length) != ESP_OK) {
        return default_value;
    }
    while (!value.empty() && value.back() == '\0') {
        value.pop_back();
    }
    return value;
}

esp_err_t Settings::SetString(const std::string& key, const std::string& value)
{
    const esp_err_t ret = CheckWritable();
    return ret != ESP_OK ? ret : Written(key, nvs_set_str(nvs_handle_, key.c_str(), value.c_str()));
}

int32_t Settings::GetInt(const std::string& key, int32_t default_value)
{
    if (nvs_handle_ == 0) {
        return default_value;
    }

    int32_t value;
    if (nvs_get_i32(nvs_handle_, key.c_str(), &value) != ESP_OK) {
        return default_value;
    }
    return value;
}

esp_err_t Settings::SetInt(const std::string& key, int32_t value)
{
    const esp_err_t ret = CheckWritable();
    return ret != ESP_OK ? ret : Written(key, nvs_set_i32(nvs_handle_, key.c_str(), value));
}

bool Settings::GetBool(const std::string& key, bool default_value)
{
    if (nvs_handle_ == 0) {
        return default_value;
    }

    uint8_t value;
    if (nvs_get_u8(nvs_handle_, key.c_str(), &value) != ESP_OK) {
        return default_value;
    }
    return value != 0;
}

esp_err_t Settings::SetBool(const std::string& key, bool value)
{
    const esp_err_t ret = CheckWritable();
    return ret != ESP_OK ? ret : Written(key, nvs_set_u8(nvs_handle_, key.c_str(), value ? 1 : 0));
}

esp_err_t Settings::GetBlob(const std::string& key, void* value, size_t* length)
{
    if (nvs_handle_ == 0) {
        return open_result_;
    }

    return nvs_get_blob(nvs_handle_, key.c_str(), value, length);
}

esp_err_t Settings::SetBlob(const std::string& key, const void* value, size_t length)
{
    const esp_err_t ret = CheckWritable();
    return ret != ESP_OK ? ret : Written(key, nvs_set_blob(nvs_handle_, key.c_str(), value, length));
}

esp_err_t Settings::EraseKey(const std::string& key)
{
    esp_err_t ret = CheckWritable();
    if (ret != ESP_OK) {
        return ret;
    }
    ret = nvs_erase_key(nvs_handle_, key.c_str());
    return ret == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : Written(key, ret);
}

esp_err_t Settings::EraseAll()
{
    const esp_err_t ret = CheckWritable();
    return ret != ESP_OK ? ret : Written("*", nvs_erase_all(nvs_handle_));
}
