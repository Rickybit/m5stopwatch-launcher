/*
 * Settings > Launcher > Icons: a page for a phone that sets the icons of the launcher.
 *
 * The watch opens the badge editor's access point and shows how to join it. The page
 * (icon_editor.html) cuts a picture to 200 x 200 pixels in the phone's browser and sends those;
 * the watch only stores them (apps/common/app_icons).
 */
#pragma once

namespace icon_editor {

/* Blocks until Done is tapped here or on the phone. */
void run();

}  // namespace icon_editor
