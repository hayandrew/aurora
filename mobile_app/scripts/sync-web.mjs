import { execFileSync } from "node:child_process";
import {
  copyFileSync,
  existsSync,
  mkdirSync,
  readFileSync,
  rmSync,
  writeFileSync,
} from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const __dirname = dirname(fileURLToPath(import.meta.url));
const appRoot = resolve(__dirname, "..");
const repoRoot = resolve(appRoot, "..");
const webUiDir = join(repoRoot, "web_ui");
const appSrcDir = join(appRoot, "src");
const wwwDir = join(appRoot, "www");

const webOnly = process.argv.includes("--web-only");

rmSync(wwwDir, { recursive: true, force: true });
mkdirSync(wwwDir, { recursive: true });

const passthroughAssets = [
  "favicon.svg",
  "favicon.ico",
  "icon-192.png",
  "manifest.webmanifest",
  "wifi_setup.html",
];

for (const file of passthroughAssets) {
  const src = join(webUiDir, file);
  if (existsSync(src)) {
    copyFileSync(src, join(wwwDir, file));
  }
}

for (const overlayFile of ["aurora-app.css", "aurora-app.js"]) {
  const src = join(appSrcDir, overlayFile);
  if (!existsSync(src)) {
    throw new Error(`Missing mobile app overlay file: ${src}`);
  }
  copyFileSync(src, join(wwwDir, overlayFile));
}

let indexHtml = readFileSync(join(webUiDir, "index.html"), "utf8");

if (!indexHtml.includes('href="aurora-app.css"')) {
  indexHtml = indexHtml.replace(
    "</head>",
    '    <link rel="stylesheet" href="aurora-app.css" />\n  </head>',
  );
}

if (!indexHtml.includes('src="aurora-app.js"')) {
  indexHtml = indexHtml.replace(
    "</body>",
    '    <script src="aurora-app.js"></script>\n  </body>',
  );
}

writeFileSync(join(wwwDir, "index.html"), indexHtml, "utf8");
console.log("[sync-web] Bundled web_ui/* + mobile overlay into mobile_app/www/");

if (!webOnly) {
  const hasIos = existsSync(join(appRoot, "ios"));
  const hasAndroid = existsSync(join(appRoot, "android"));
  if (hasIos || hasAndroid) {
    console.log("[sync-web] Running Capacitor native sync...");
    execFileSync("npx", ["cap", "sync"], {
      cwd: appRoot,
      stdio: "inherit",
    });
  }
}
