<p align="center">
  <img src="logo_trans.png" alt="m3talun1t3d Logo" width="360" />
</p>

<h1 align="center">m3talun1t3d</h1>
<h3 align="center">Native Wii U Downloader & Title Manager</h3>

<p align="center">
  A native Wii U homebrew application for Aroma and Cafe OS that allows you to browse, search, download, and install Wii U games, updates, DLC, and Virtual Console titles directly from Nintendo's Content Delivery Network (NUS) to <b>USB Storage</b> or <b>NAND (System Memory)</b>.
</p>

---

## Features

- **Categorized Title Catalog (3,746+ Titles Pre-loaded):**
  - **Wii U Games** (Retail & eShop releases)
  - **Wii Games** (Digital Wii disc releases like *Super Mario Galaxy 2*, *Xenoblade Chronicles*, *Metroid Prime Trilogy*, etc.)
  - **GameCube Injects & Custom Titles**
  - **Virtual Console Retro Platforms:**
    - Nintendo 64 (N64)
    - Game Boy Advance (GBA)
    - Nintendo DS (NDS)
    - Super Nintendo (SNES)
    - Nintendo Entertainment System (NES)
    - Virtual Console Other (TurboGrafx-16, MSX)
  - **Game Updates & Patches**
  - **Downloadable Content (DLC)**
  - **Demos**
  - Real-time text search and region filtering (USA, EUR, JPN).

- **Installed Title Scanner & Batch "Update All":**
  - Automatically queries installed games on both USB storage and NAND memory via `/dev/mcp`.
  - Detects available updates from the CDN and provides one-click **"Update All to USB"** and **"Update All to NAND"** batch queues.

- **Direct CDN Downloads & Automated Installation:**
  - Streams directly from Nintendo Update Servers using `libcurl` (`nsysnet.rpl`).
  - Automatically parses Title Metadata (`title.tmd`) and downloads all encrypted chunks (`.app`, `.h3`).
  - Generates fake tickets (`title.tik`) on-the-fly using `mbedtls` (MD5 + PBKDF2 + AES-128-CBC) with embedded root certificates when official tickets are unavailable.
  - Automatically installs the downloaded WUP package to USB or NAND using the Wii U's native Media Control Program (`/dev/mcp`), and automatically purges the temporary staging folder (`sd:/install/wup_temp/`) when finished.

- **True Hardware Multithreading (Core 0 Background Worker):**
  - Downloads and installations run on a dedicated native `OSThread` pinned to **Core 0** with a 256 KB stack.
  - The Dear ImGui user interface runs on **Core 1**, ensuring the GamePad interface never freezes or stutters during network activity or installation.

- **GamePad-Optimized High-Contrast Interface:**
  - Custom dark theme with sharp, high-contrast TrueType typography (`Roboto-Medium` at 30px / 22px).
  - Clear 3-column layout (`Title Information` | `Status` | `Install Action`) designed for instant readability.
  - Real-time UI and font scaling slider in the Settings tab.

---

## Gamepad Controls

| Button | Action |
| :--- | :--- |
| **D-Pad / Left Stick** | Navigate buttons, tables, and tabs |
| **Button A** | Select / Activate button / Install |
| **Button B** | Cancel / Go back / Dismiss dialog |
| **Button X** | Quick-toggle destination target (`[USB Storage]` vs `[NAND Memory]`) |
| **Button Y** | Switch active tab |
| **Button - (Minus)** | Exit application to Wii U Menu |

---

## Installation

### For Aroma CFW:
1. Download **`m3talun1t3d.wuhb`** from the [Releases](releases/) folder.
2. Copy `m3talun1t3d.wuhb` to your SD card at:
   ```
   sd:/wiiu/apps/m3talun1t3d/m3talun1t3d.wuhb
   ```
3. Insert the SD card into your Wii U and boot into **Aroma**.
4. Launch **m3talun1t3d** from your Wii U Menu or Homebrew Launcher.

---

## Building from Source

### Prerequisites
- devkitPro with `devkitPPC` and `wut` installed.
- Required portlibs (install via MSYS2 `pacman`):
  ```bash
  pacman -S wiiu-curl wiiu-sdl2 wiiu-mbedtls ppc-zlib ppc-brotli
  ```

### Compilation
Open a terminal in the project directory and run:
```bash
make
```

### Build Artifacts
- `m3talun1t3d.wuhb`: Ready-to-use Aroma homebrew bundle with custom icon and splash screens.
- `m3talun1t3d.rpx`: Executable for WUP channel packaging.

---

## Credits & Acknowledgements

- **m3talun1t3d** - Application development, design, and branding.
- **Xpl0itU** - Creator of the original desktop WiiUDownloader.
- **V10lator** - NUSspli database and keygen inspiration.
- **devkitPro & WUT Team** - Wii U homebrew toolchain and portlibs.
- **ocornut** - Dear ImGui library.
