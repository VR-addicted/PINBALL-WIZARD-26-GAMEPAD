# 🕹️ PINBALL WIZARD 26 RGB (Next-Gen VR & Universal Pinball Controller) — BETA

[![Branch](https://img.shields.io/badge/Branch-BETA%20(Work%20in%20Progress)-orange.svg)](https://github.com/VR-addicted/PINBALL-WIZARD-26-GAMEPAD/tree/beta)
[![Platform](https://img.shields.io/badge/Platform-ESP32--P4%20(RISC--V%20360MHz)-blue.svg)](https://github.com/VR-addicted/PINBALL-WIZARD-26-GAMEPAD)
[![Co-Processor](https://img.shields.io/badge/Wireless-ESP32--C6%20(BT%205.x%20%2F%20Wi--Fi)-purple.svg)](https://github.com/VR-addicted/PINBALL-WIZARD-26-GAMEPAD)
[![Framework](https://img.shields.io/badge/Framework-Pure%20ESP--IDF%205.4.4-green.svg)](https://github.com/VR-addicted/PINBALL-WIZARD-26-GAMEPAD)
[![Status](https://img.shields.io/badge/Status-BETA%20%2F%20Under%20Construction-red.svg)](https://github.com/VR-addicted/PINBALL-WIZARD-26-GAMEPAD/tree/beta)

> [!WARNING]
> **BETA BRANCH — WORK IN PROGRESS (NOT FOR PRODUCTION)**
> You are viewing the active **`beta` development branch**. Changes here are **still under construction**, may contain experimental features or bugs, and might **not be fully functional or field-tested** yet.
>
> 👉 Looking for the stable, field-tested release? Switch to the **[`main` branch](https://github.com/VR-addicted/PINBALL-WIZARD-26-GAMEPAD/tree/main)**.

> [!NOTE]
> **Field-Tested & Ready — More Uploads Coming Soon!**
> The **Pinball Wizard 26** has been actively tested in this exact hardware & firmware state for **over 3 months** and has been running rock-solid. Everything here is already working in daily use—it just takes a little time to upload all the remaining finished materials.
>
> **Coming shortly:**
> - 📸 Additional photos, build details & **UI screenshots**
> - 📖 Complete **User Manual** & **CAD files**
> - 🌐 **Web Firmware Uploader** (flash directly from your browser)
> - 📱 **Android Companion App** (runs on Android smartphones/tablets as well as directly on **Meta Quest** — *completely optional and not required to use the controller, just a nice-to-have!*)

**The world’s first telescopic, ergonomically adaptive, and quad-powered VR & Universal Pinball Controller.**

The **Pinball Wizard 26 (PBWZ-26)** is the next-generation evolution of the [Pinball Wizard 25](https://github.com/VR-addicted/PINBALL-WIZARD-25-GAMEPAD). Designed to bridge the gap between physical arcade haptics and virtual reality immersion, it delivers ultra-low-latency input, rich visual feedback, and true all-day VR power—whether you're playing *Pinball FX VR* on Meta Quest or pro-level pinball sims on PC.

---

### 🔗 Live 3D Model Preview (Fusion 360)
Explore every screw, rotor pod, and cable channel directly in your browser:

[![Pinball Wizard 26 RGB - 4.3" Display & 7-Segment Model](PICTURES/PBWZ26RGB-7SEG-P4-43Inch_display.JPEG)](https://a360.co/4klBXuF)

👉 **[Open Interactive 3D Model in Browser](https://a360.co/4klBXuF)**

---

## 📸 Hardware & CAD Gallery

| X-Ray & Wireless Foot Pedal | Main Body, Display & Telescopic Rods |
| :---: | :---: |
| ![PBWZ-26 X-Ray Cutaway & Foot Pedal](PICTURES/pbwz26-x-ray.jpg) | ![PBWZ-26 Main Body & Buttons](PICTURES/PBWZ26-mainbody-buttons.jpg) |
| *X-Ray cutaway showing internal 18650 cells, rotor pod, speaker grille, wireless foot pedal & test print* | *Centerpiece with 4.3" touchscreen, 7-segment display, front buttons & telescopic aluminum rods* |

| Standardized M3×10 mm Hardware | Modular Bottom Plates |
| :---: | :---: |
| ![PBWZ-26 Standardized M3 Screws](PICTURES/PBWZ26-screws-all-same-length-M3.jpg) | ![PBWZ-26 Two Different Bottom Plates](PICTURES/Two-Different_bottom-Plates.jpg) |
| *All-same-length M3 × 10 mm screws & inserts across chassis and telescopic rails* | *Two bottom plate variants flanking the central ESP32-P4 4.3" display module* |

---

## 🚀 Key Innovations

### ⚡ Dual-Chip RISC-V Architecture (ESP32-P4 + ESP32-C6)
* **Main Compute:** Upgraded from Xtensa (200 MHz) to **ESP32-P4 Dual-Core RISC-V @ 360 MHz** with modern high-speed interfaces and hardware accelerators.
* **Dedicated Wireless Co-Processor:** Independent **ESP32-C6** chip handling **Bluetooth 5.x LE** and **Wi-Fi / ESP-NOW** over high-speed SDIO—keeping input polling and display rendering completely stutter-free.

### 🖥️ 4.3" IPS Touchscreen + Retro 7-Segment Score Display
* **Upgraded Display:** Jumped from 3.2" (320×240) to a crisp **4.3" (800×480) capacitive IPS touchscreen** with a custom sprite-based touch UI.
* **7-Segment Score Display:** Classic arcade aesthetics integrated right into the centerpiece.
* **Built-In Audio:** Onboard audio codec & amplifier for synchronized boot effects, UI feedback, and sound output.

### 🔋 Quad-Cell "Quest-Charge" Power System (12,000 mAh)
* **4× 18650 Li-Ion Power Bank:** Built-in **12,000 mAh** power bank with a dedicated status display.
* **Play & Charge:** Powers the controller and all addressable RGB LEDs while simultaneously keeping your **Meta Quest / VR headset** charged during marathon sessions.

### 📏 Telescopic "Width-Adjust" Chassis (50 – 64 cm)
* **14 cm Extension Range:** Expands smoothly from **50 cm to 64 cm** (up from 50–60 cm on PW-25) to match the physical scale of virtual pinball tables in VR.
* **Play Anywhere:** Slide it over your desktop keyboard, rest it on your lap, or wedge it comfortably on the couch.
* **Optional Magnetic Feet:** Snap onto metal frames (such as cloth drying racks) for an instant, rock-solid standing setup.

### 🔄 Upgraded Rotatable Button Pods (Rotor System)
* **Custom Ergonomics:** Larger rotor pods housing **30 mm + 24 mm Qanba Gravity RGB** buttons on each side—rotate the pods to match your natural wrist and hand angle.

### 🛠️ Builder-Friendly Mechanical Design
* **No PCB Soldering Required:** Wire-only connections make assembly accessible even without soldering experience.
* **Standardized Hardware:** Almost exclusively **M3 × 10 mm** screws (50+ screws total) for straightforward sourcing.
* **Improved Cableways:** Dedicated internal channels for clean routing of power, display, audio, and RGB wiring.
* **Easy Aluminum Rods:** Includes 3D-printable marking and drilling jigs/tools for accurate rod fabrication.

---

## 🎮 Firmware & Software Features

Built in **pure ESP-IDF 5.4.4** (no Arduino/PlatformIO overhead) for maximum responsiveness:

* 🌐 **Universal Output Modes (BT & USB-C):**
  * **Bluetooth 5.x LE HID:** Composite Gamepad + 6KRO Keyboard with **4-Bank Pairing** (switch effortlessly between up to **4 paired hosts**, e.g., Meta Quest, PC, Tablet, Steam Deck) and **BLE X-Input** support.
  * **Wired USB-C:** Low-latency **USB HID**, **USB X-Input**, and **USB CDC** modes.
  * **Custom Device Identity on Display:** Change the **Bluetooth device name** (e.g., to `X-Arcade` or any custom name) and **VID:PID** directly on the 4.3" touchscreen—no recompiling needed.
* 🗺️ **Unlimited On-Device Maps & Touch Key Mapper:**
  * Create and store **as many controller maps/profiles as you want** (limited only by available flash storage) and remap any physical button, nudge direction, or plunger directly on the 4.3" touchscreen using the integrated on-screen QWERTY keyboard & hex keypad.
* 🔀 **Smart Shift-Key Layer:**
  * Tap the Front-Left button for its primary action, or hold it to activate the **Shift Layer** (all LEDs turn blue and every button + nudge switches to its secondary function).
* 🎯 **Virtual Touch Plunger:**
  * Pull-back touch plunger assignable to any analog axis or trigger (`Joy Right Y-`, `RT`, `LT`, etc.).
* 🧭 **Gyro Nudge Engine:**
  * Built-in motion nudge with a live **2D bubble level**, adjustable deadzone, and configurable tilt trigger threshold.
* 🦶 **Wireless Foot Pedal (ESP-NOW):**
  * Low-latency wireless foot pedal input for "Action Mode" or extra full-body pinball controls.
* 🌈 **Addressable RGB Lighting (50× WS2812):**
  * Full perimeter underglow and reactive animations (boot rainbow celebration, shift-mode indicator, ambient glow).
* 🔧 **Built-In Utilities:**
  * Synchronized multimedia boot intro, integrated **Hardware Diagnostics** menu, **Config Backup/Restore**, **Autonomous ESP32-C6 Firmware Flasher**, and **Deep Sleep** power management.

---

## 📦 What's in This Repository

| Folder | Description |
| :--- | :--- |
| [`FIRMWARE/`](FIRMWARE/) | Pre-compiled binary files (`P4-ST7701s-FB.bin`, `bootloader.bin`, `partition-table.bin`, `storage.bin`, and ESP32-C6 `network_adapter` firmware) ready for flashing. |
| [`data/`](data/) | LittleFS filesystem assets (UI backgrounds, sprites, top banners, fonts, WAV audio, C6 firmware info) required on the device. |
| [`main/`](main/) | Pure ESP-IDF 5.4.4 C/C++ firmware source code. |
| [`PICTURES/`](PICTURES/) | Project photos, renders, and hardware previews. |

---

## 🤝 Join the Project & Hardware Kits

Are you an **ESP32 developer**, **3D printing enthusiast**, or **VR pinball addict**? Contributions, feedback, and star ratings are always welcome!

* **Interested in building your own, helping with development, or partnering on all-inclusive hardware kits?** Feel free to reach out! Having complete parts kits available for the community is a big goal for future releases.
* **Software & Release Note:** Firmware is actively developed and pre-built binaries are already included in `FIRMWARE/`. Further polish, documentation, and additional media will be added continuously.

### 🔗 Check Out the Predecessor
Take a look at the original **Pinball Wizard 25**:
👉 **[https://github.com/VR-addicted/PINBALL-WIZARD-25-GAMEPAD](https://github.com/VR-addicted/PINBALL-WIZARD-25-GAMEPAD)**

---

### 👋 Behind the Project
Built with passion for VR pinball, tactile arcade hardware, and open tinkering:

<img src="PICTURES/thecreator.jpg" alt="The Creator" width="240" />

*— Happy flipping! See you on the virtual tables.*

---

## ⚖️ AI-Generation Disclosure & Legal Notice

* **AI-Generated Content:** All **code, graphics (GFX), and sound assets** in this repository are **AI-generated**.
* **Manual Engineering:** Only the **CAD** and **PCB** files are manually created by the author (placing footprints without layout is manual work; AI may or may not play a role in future PCB layout).
* 📄 **Full Details:** See [LEGAL.md](LEGAL.md) for the complete AI-generation disclosure and legal notice.

> [!CAUTION]
> **Liability Disclaimer & Builder Requirements (Haftungsausschluss)**
> - **DIY at Your Own Risk:** Reproducing, modifying, or operating this hardware is strictly at your own risk. The author assumes no liability for any personal injury, property damage, or other losses.
> - **Lithium Battery Warning:** This build involves **18650 Lithium-Ion batteries**. Improper handling, short-circuits, or incorrect charging can lead to **fire, explosion, or severe injury**. Handle lithium cells with extreme care and use appropriate protection circuits.
> - **Skill Level:** This project is aimed at **intermediate to experienced builders** who have the skills to build or tune a 3D printer themselves—with those skills, you are well-equipped for this build.
