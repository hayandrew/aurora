# Aurora Mobile App (iOS & Android)

Native iOS and Android wrapper for the **Aurora 256-LED Visualizer**, powered by **Capacitor 8**.

The mobile app shares **100% of its UI** directly with [`../web_ui/index.html`](../web_ui/index.html) so the built-in ESP32 Web UI and the native apps always look, feel, and behave identically — while giving mobile users:
- **0 ms instant UI startup** (served locally on the phone instead of streamed over 2.4 GHz Wi-Fi from the ESP32).
- **Automatic multi-panel mDNS / Bonjour discovery** (`_aurora._tcp` and `_http._tcp`) with 1-tap panel switching from the top-left status pill.
- **In-App Wi-Fi Onboarding** (`AuroraNative` plugin) so new or reset `Aurora-Setup-XXXX` panels can be joined, named, connected to 2.4 GHz Wi-Fi, and handed back to home Wi-Fi directly inside the app.

---

## Architecture

```text
mobile_app/
├── capacitor.config.json        # App ID (com.andyhay.aurora), CapacitorHttp, SystemBars
├── package.json                 # Build, sync, and asset scripts
├── scripts/
│   ├── sync-web.mjs             # Copies ../web_ui/* + mobile overlay into www/ & runs cap sync
│   └── generate-assets.mjs      # Generates antialiased Aurora PNG icons & splash screens
├── src/
│   ├── aurora-app.css           # App-only panel switcher pill & <dialog> styles
│   └── aurora-app.js            # Panel discovery, saved panels, and in-app Wi-Fi setup wizard
├── ios/                         # Native Xcode project (Swift Package Manager + AuroraNativePlugin.swift)
└── android/                     # Native Android Studio project (Gradle + AuroraNativePlugin.java)
```

---

## Day-to-Day Development & Sync Workflow

Whenever you update [`../web_ui/index.html`](../web_ui/index.html) (for example, adding a new visualizer or tweaking controls), sync those changes into both the iOS and Android apps with one command:

```bash
cd mobile_app
npm run sync
```

Regenerate all iOS and Android launcher icons and splash screens anytime with:

```bash
npm run assets
```

### Fast Desktop Browser Testing (No Rebuild Needed)

Because firmware API endpoints include `Access-Control-Allow-Origin: *` and [`web_ui/index.html`](../web_ui/index.html) supports `?app=1` and `?host=<panel-ip>`, you can test mobile app mode right in Chrome or Safari on your Mac against a live physical panel:

```bash
cd mobile_app
npm run build:web
npx --yes serve www -l 5173
# Open http://localhost:5173/?app=1&host=192.168.1.50
```

---

## Building & Running on iOS (Xcode)

1. Install **Xcode** from the Mac App Store and point CLI tools to it:
   ```bash
   sudo xcode-select -s /Applications/Xcode.app/Contents/Developer
   ```
2. Open the iOS project in Xcode:
   ```bash
   cd mobile_app
   npm run sync
   npm run open:ios
   ```
3. In Xcode, select the **App** target → **Signing & Capabilities** → choose your **Team** (Apple ID or Apple Developer Team).
4. Choose an iPhone Simulator or a USB-connected iPhone and press **Run (⌘R)**.

> **Optional Paid Apple Developer Capability (1-Tap Hotspot Join):**
> To enable iOS's in-app *"Aurora wants to join Wi-Fi Network 'Aurora-Setup'?"* prompt (`NEHotspotConfigurationManager`), click **+ Capability** under **Signing & Capabilities** in Xcode and add **Hotspot Configuration** (requires a paid Apple Developer Program account). Without that entitlement, the app still builds cleanly on free Personal Team accounts and falls back to a 1-tap **Open Wi-Fi Settings** button with automatic background detection of `192.168.4.1`.

---

## Building & Running on Android (Android Studio)

1. Install **Android Studio** (includes Android SDK & JDK 21).
2. Open the Android project:
   ```bash
   cd mobile_app
   npm run sync
   npm run open:android
   ```
3. Wait for initial Gradle sync to finish, then select an Android Emulator or USB-connected Android phone (with USB Debugging enabled) and click **Run ▶**.
4. To build a shareable `.apk` for direct installation on Android phones:
   - In Android Studio: **Build → Build Bundle(s) / APK(s) → Build APK(s)**.
