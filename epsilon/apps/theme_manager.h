#pragma once

#include <apps/i18n.h>
#include <kandinsky/color.h>
#include <stdint.h>

#include "../../shared/ion/src/device/include/n0120/config/board.h"
#include "apps_window.h"

class ThemeManager {
 public:
  static void init();
  static bool isValid() { return s_valid; }

  // themeCount() includes the virtual "Default" entry at index 0, so it is
  // (number of flashed themes) + 1 whenever the Theme Area is valid.
  static int themeCount() {
    return s_valid ? (int)s_header->themeCount + 1 : 0;
  }

  // Raw access to a FLASHED theme entry, 0-based within the Theme Area
  // (i.e. NOT offset by the virtual "Default" entry). Returns nullptr if
  // index is out of range. Most callers should go through
  // selectTheme()/currentEntry()-backed accessors (hasWallpaper(),
  // hasPalette(), ...) instead.
  static const Ion::Device::Board::Config::ThemeEntry* entry(int index);

  // --- Theme selection -----------------------------------------------
  // Index 0 is a virtual "Default" theme that is not backed by any
  // flashed ThemeEntry: selecting it makes every accessor below behave
  // exactly as if the Theme Area were invalid/empty (no wallpaper, no
  // palette, no icons), which restores Escher's builtin palette/icons.
  // Indices [1, themeCount()) map to flashed entries at index-1.
  static int selectedTheme() { return s_selectedTheme; }
  // No-op (keeps previous selection) if index is out of range.
  static void selectTheme(int index);
  static bool isRestrictedByExamMode();

  // --- Wallpaper of the CURRENTLY SELECTED theme ----------------------
  // All of these read the currently selected theme's entry; they return
  // false/0/nullptr if the Theme Area is invalid or the theme has no
  // wallpaper, so callers can always fall back gracefully (e.g. an
  // unflashed Theme Area, or a theme built without a wallpaper.png).
  static bool hasWallpaper();
  static int wallpaperWidth();
  static int wallpaperHeight();

  // Returns a pointer to a decompressed buffer holding the wallpaper chunk
  // that contains pixel row `globalY` (0 <= globalY < wallpaperHeight()).
  // *localY is set to the row's index within that returned buffer.
  // Returns nullptr if there is no wallpaper or globalY is out of range.
  //
  // The buffer comes from a small multi-slot LRU cache shared by every
  // caller (AppCell, Controller, ...); it stays valid until the slot is
  // recycled by a later call - copy out what you need (memcpy) before
  // calling again.
  static const KDColor* wallpaperChunkContaining(int globalY, int* localY);

  // --- Icons of the CURRENTLY SELECTED theme --------------------------
  // Maps a builtin app's name to its theme icon slot (0..ThemeIconCount-1),
  // matching the FIXED_ICON_FILES order in generate_themes.py. Returns -1 if
  // this app has no themed-icon slot (e.g. unknown/new app).
  static int iconIndexForApp(I18n::Message appName);

  // True if the current theme actually provides an icon for that slot
  // (the slot can exist in the mapping above but be missing from the
  // flashed binary, like "stat_icon.png" in the sample report), in a known
  // format (ThemeEntry::iconFormat: raw or LZ4).
  static bool hasIcon(int iconIndex);

  // Returns a read-only pointer to the iconWidth * iconHeight RGB565 pixels of
  // the icon, or nullptr if the icon is unavailable.
  // Depending on ThemeEntry::iconFormat:
  // - raw (ThemeIconFormatRaw565): the pointer goes straight into flash (zero
  //   copy, nothing to decompress, valid as long as the Theme Area is).
  //   nullptr if the size of the blob does not match iconWidth * iconHeight or
  //   it is not aligned on k_iconAlignment bytes.
  // - LZ4 (ThemeIconFormatLZ4): the icon is decompressed (and cached) into a
  //   slot of a small multi-slot LRU cache. Same caching contract as
  //   wallpaperChunkContaining: copy out what you need before the slot may be
  //   recycled by a later call for a different icon/theme. nullptr if
  //   iconWidth * iconHeight is not the fixed icon size
  //   (Home::AppCell::k_iconWidth * k_iconHeight).
  static constexpr uintptr_t k_iconAlignment = 4;
  static const KDColor* iconPixels(int iconIndex, int iconWidth, int iconHeight);

  // --- Debug / introspection (any flashed entry, not only the selected) --
  struct WallpaperInfo {
    uint32_t width;
    uint32_t height;
    uint32_t chunkRows;
    uint32_t chunkCount;
  };
  // Reads the header of `e`'s wallpaper blob. False if it has no wallpaper.
  static bool wallpaperInfo(const Ion::Device::Board::Config::ThemeEntry* e,
                            WallpaperInfo* info);

  // The wallpaper and icon decompression buffers live in the external apps RAM
  // range: call this once an external app has exited, as it may have
  // overwritten them.
  static void invalidateCaches();

  // --- Palette of the CURRENTLY SELECTED theme ------------------------
  // True if the current theme actually provides a palette (a Theme Area
  // can have isPalette == 0, e.g. a theme with only a wallpaper).
  static bool hasPalette();

  /* Reads the currently selected theme's palette blob and gives its colors,
   * by name, to Escher::SaltyPalette. If the current theme has no palette
   * (including the virtual "Default" theme), resets Escher's colors to their
   * compiled-in defaults instead of leaving a previously applied theme's
   * colors in place.
   *
   * The blob is self-describing (see encode_palette() in generate_themes.py),
   * so what a theme contains is only decided by the Theme Area, never by the
   * build: uint32 magic, uint32 count, then `count` records of
   *   char name[32] (NUL-terminated), uint32 color (0x00RRGGBB),
   * little-endian and unaligned (read byte by byte). */
  static constexpr uint32_t k_paletteMagic = 0x324C4150;  // "PAL2"
  static constexpr size_t k_paletteHeaderSize = 8;
  static constexpr size_t k_paletteNameSize = 32;
  static constexpr size_t k_paletteRecordSize = k_paletteNameSize + 4;
  // Number of colors of a theme's palette, 0 if it has none or it is invalid
  static uint32_t paletteColorCount(
      const Ion::Device::Board::Config::ThemeEntry* e);
  static void applyPalette();

  // --- Variables of the CURRENTLY SELECTED theme ----------------------
  // Read directly from the ThemeEntry (see VARIABLE_DEFS in
  // generate_themes.py); return the same default as an unflashed/invalid
  // Theme Area (0) when there is no current entry, so callers never need
  // to check isValid()/hasXxx() first.
  static int defaultCircleLevel();
  static bool isAppNameBackgroundHover();
  // True if the title bar battery uses the Upsilon pictogram
  static bool isUpsilonBattery();

  static void refreshTheme(AppsWindow* window);

  /* Base address of the Theme Area: the fixed external flash address on the
   * calculator, the buffer received from the page on the simulators (0 if
   * nothing was received yet). All the code reading the Theme Area must go
   * through it instead of using ThemeAreaStart directly. */
  static uintptr_t areaBase();

  /* Simulators only (always false on the calculator): applies the Theme Area
   * received through IonSimulatorLoadThemeArea. Must be called from the event
   * loop. The caller is in charge of refreshing the display. */
  static bool applyPendingThemeArea();

 private:
  static const Ion::Device::Board::Config::ThemeEntry* currentEntry();

  static const Ion::Device::Board::Config::ThemeAreaHeader* s_header;
  static bool s_valid;
  static int s_selectedTheme;
};