import { deflateSync } from "node:zlib";
import { existsSync, readFileSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const __dirname = dirname(fileURLToPath(import.meta.url));
const appRoot = resolve(__dirname, "..");

// CRC32 lookup table for valid PNG chunks
const CRC_TABLE = new Uint32Array(256);
for (let n = 0; n < 256; n++) {
  let c = n;
  for (let k = 0; k < 8; k++) {
    c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  }
  CRC_TABLE[n] = c >>> 0;
}

function crc32(buf) {
  let c = 0xffffffff;
  for (let i = 0; i < buf.length; i++) {
    c = CRC_TABLE[(c ^ buf[i]) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}

function pngChunk(type, data) {
  const typeBuf = Buffer.from(type, "ascii");
  const lenBuf = Buffer.alloc(4);
  lenBuf.writeUInt32BE(data.length, 0);
  const crcInput = Buffer.concat([typeBuf, data]);
  const crcBuf = Buffer.alloc(4);
  crcBuf.writeUInt32BE(crc32(crcInput), 0);
  return Buffer.concat([lenBuf, typeBuf, data, crcBuf]);
}

function encodePNG(width, height, rawScanlines, hasAlpha) {
  const sig = Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]);
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(width, 0);
  ihdr.writeUInt32BE(height, 4);
  ihdr[8] = 8; // 8-bit depth
  ihdr[9] = hasAlpha ? 6 : 2; // 6 = RGBA, 2 = RGB (opaque for iOS App Store icon)
  ihdr[10] = 0;
  ihdr[11] = 0;
  ihdr[12] = 0;

  const compressed = deflateSync(rawScanlines, { level: 6 });
  return Buffer.concat([
    sig,
    pngChunk("IHDR", ihdr),
    pngChunk("IDAT", compressed),
    pngChunk("IEND", Buffer.alloc(0)),
  ]);
}

function clamp01(v) {
  return v < 0 ? 0 : v > 1 ? 1 : v;
}

function lerp(a, b, t) {
  return a + (b - a) * t;
}

function lerpColor3(c0, c1, c2, midStop, t) {
  const u = clamp01(t);
  if (u <= midStop) {
    const k = u / midStop;
    return [
      lerp(c0[0], c1[0], k),
      lerp(c0[1], c1[1], k),
      lerp(c0[2], c1[2], k),
    ];
  }
  const k = (u - midStop) / (1 - midStop);
  return [
    lerp(c1[0], c2[0], k),
    lerp(c1[1], c2[1], k),
    lerp(c1[2], c2[2], k),
  ];
}

// Background gradient stops (#131c36 -> #090d16 -> #030712)
const BG_C0 = [0x13, 0x1c, 0x36];
const BG_C1 = [0x09, 0x0d, 0x16];
const BG_C2 = [0x03, 0x07, 0x12];
const GLOW_RGB = [0x63, 0x66, 0xf1];

// Waveform gradient stops (#8b5cf6 -> #6366f1 -> #22d3ee)
const WAVE_C0 = [0x8b, 0x5c, 0xf6];
const WAVE_C1 = [0x63, 0x66, 0xf1];
const WAVE_C2 = [0x22, 0xd3, 0xee];

// 5 Aurora bars in 64x64 coordinate space
const BARS = [
  { dx: -18, halfLen: 4.5 },
  { dx: -9, halfLen: 12.5 },
  { dx: 0, halfLen: 20.5 },
  { dx: 9, halfLen: 12.5 },
  { dx: 18, halfLen: 4.5 },
];

function renderAuroraAsset(outPath, width, height, style) {
  const hasAlpha = style === "round" || style === "foreground";
  const channels = hasAlpha ? 4 : 3;
  const stride = 1 + width * channels;
  const buf = Buffer.alloc(stride * height);

  const cx = width * 0.5;
  const cy = height * 0.5;
  const minDim = Math.min(width, height);

  let boxScale;
  if (style === "foreground") {
    boxScale = (minDim * 0.62) / 64.0;
  } else if (style === "splash") {
    boxScale = (minDim * 0.22) / 64.0;
  } else {
    boxScale = minDim / 64.0;
  }

  const barRadius = 2.6 * boxScale;
  const scaledBars = BARS.map((b) => ({
    x: cx + b.dx * boxScale,
    halfLen: b.halfLen * boxScale,
  }));
  const waveLeft = cx - 20.5 * boxScale;
  const waveSpan = Math.max(1, 41.0 * boxScale);
  const glowRadius = minDim * (style === "splash" ? 0.34 : 0.52);
  const roundRadius = minDim * 0.48;
  const invDiag = 1 / Math.max(1, width + height);

  // Fast bounding box for the 5 waveform bars
  const barsMinX = cx - 22 * boxScale - barRadius - 2;
  const barsMaxX = cx + 22 * boxScale + barRadius + 2;
  const barsMinY = cy - 22 * boxScale - barRadius - 2;
  const barsMaxY = cy + 22 * boxScale + barRadius + 2;

  for (let y = 0; y < height; y++) {
    const rowOff = y * stride;
    buf[rowOff] = 0; // PNG filter type 0 (None)
    const py = y + 0.5;
    const dyCenter = py - cy;
    const inBarY = py >= barsMinY && py <= barsMaxY;

    for (let x = 0; x < width; x++) {
      const px = x + 0.5;
      const off = rowOff + 1 + x * channels;

      let circleAlpha = 1.0;
      if (style === "round") {
        const distCenter = Math.hypot(px - cx, dyCenter);
        circleAlpha = clamp01(roundRadius + 0.5 - distCenter);
        if (circleAlpha <= 0) {
          buf[off] = 0;
          buf[off + 1] = 0;
          buf[off + 2] = 0;
          buf[off + 3] = 0;
          continue;
        }
      }

      // Compute antialiased SDF coverage for the 5 vertical capsules
      let barCov = 0;
      if (inBarY && px >= barsMinX && px <= barsMaxX) {
        let minDist = 1e9;
        for (let i = 0; i < 5; i++) {
          const bar = scaledBars[i];
          const adx = Math.abs(px - bar.x);
          if (adx > barRadius + 1.5) continue;
          const clampedDy = Math.max(0, Math.abs(dyCenter) - bar.halfLen);
          const d = Math.hypot(adx, clampedDy) - barRadius;
          if (d < minDist) minDist = d;
        }
        barCov = clamp01(0.5 - minDist);
      }

      if (style === "foreground") {
        if (barCov <= 0) {
          buf[off] = 0;
          buf[off + 1] = 0;
          buf[off + 2] = 0;
          buf[off + 3] = 0;
        } else {
          const wt = (px - waveLeft) / waveSpan;
          const wc = lerpColor3(WAVE_C0, WAVE_C1, WAVE_C2, 0.55, wt);
          buf[off] = Math.round(wc[0]);
          buf[off + 1] = Math.round(wc[1]);
          buf[off + 2] = Math.round(wc[2]);
          buf[off + 3] = Math.round(barCov * 255);
        }
        continue;
      }

      // Background linear gradient + radial indigo glow
      const bt = (x + y) * invDiag;
      const bg = lerpColor3(BG_C0, BG_C1, BG_C2, 0.55, bt);
      const rDist = Math.hypot(px - cx, dyCenter);
      if (rDist < glowRadius) {
        const g = (1 - rDist / glowRadius) * 0.28;
        bg[0] = lerp(bg[0], GLOW_RGB[0], g);
        bg[1] = lerp(bg[1], GLOW_RGB[1], g);
        bg[2] = lerp(bg[2], GLOW_RGB[2], g);
      }

      if (barCov > 0) {
        const wt = (px - waveLeft) / waveSpan;
        const wc = lerpColor3(WAVE_C0, WAVE_C1, WAVE_C2, 0.55, wt);
        bg[0] = lerp(bg[0], wc[0], barCov);
        bg[1] = lerp(bg[1], wc[1], barCov);
        bg[2] = lerp(bg[2], wc[2], barCov);
      }

      buf[off] = Math.round(bg[0]);
      buf[off + 1] = Math.round(bg[1]);
      buf[off + 2] = Math.round(bg[2]);
      if (hasAlpha) {
        buf[off + 3] = Math.round(circleAlpha * 255);
      }
    }
  }

  writeFileSync(outPath, encodePNG(width, height, buf, hasAlpha));
}

// 1. iOS Universal 1024x1024 Opaque AppIcon & 2732x2732 Launch Splash
const iosAssets = join(appRoot, "ios/App/App/Assets.xcassets");
if (existsSync(iosAssets)) {
  renderAuroraAsset(
    join(iosAssets, "AppIcon.appiconset/AppIcon-512@2x.png"),
    1024,
    1024,
    "opaque",
  );
  const splashPath = join(iosAssets, "Splash.imageset/splash-2732x2732.png");
  renderAuroraAsset(splashPath, 2732, 2732, "splash");
  const splashBytes = readFileSync(splashPath);
  writeFileSync(
    join(iosAssets, "Splash.imageset/splash-2732x2732-1.png"),
    splashBytes,
  );
  writeFileSync(
    join(iosAssets, "Splash.imageset/splash-2732x2732-2.png"),
    splashBytes,
  );
  console.log("[generate-assets] Generated iOS AppIcon (1024x1024 opaque) & Launch Splash");
}

// 2. Android Launcher Icons (Adaptive Foreground, Square, Round) & Splash Screens
const androidRes = join(appRoot, "android/app/src/main/res");
if (existsSync(androidRes)) {
  const mipmaps = [
    ["mipmap-mdpi", 48, 108],
    ["mipmap-hdpi", 72, 162],
    ["mipmap-xhdpi", 96, 216],
    ["mipmap-xxhdpi", 144, 324],
    ["mipmap-xxxhdpi", 192, 432],
  ];
  for (const [dir, launcher, fg] of mipmaps) {
    renderAuroraAsset(join(androidRes, dir, "ic_launcher.png"), launcher, launcher, "opaque");
    renderAuroraAsset(join(androidRes, dir, "ic_launcher_round.png"), launcher, launcher, "round");
    renderAuroraAsset(join(androidRes, dir, "ic_launcher_foreground.png"), fg, fg, "foreground");
  }

  const splashes = [
    ["drawable", 480, 320],
    ["drawable-port-mdpi", 320, 480],
    ["drawable-port-hdpi", 480, 800],
    ["drawable-port-xhdpi", 720, 1280],
    ["drawable-port-xxhdpi", 960, 1600],
    ["drawable-port-xxxhdpi", 1280, 1920],
    ["drawable-land-mdpi", 480, 320],
    ["drawable-land-hdpi", 800, 480],
    ["drawable-land-xhdpi", 1280, 720],
    ["drawable-land-xxhdpi", 1600, 960],
    ["drawable-land-xxxhdpi", 1920, 1280],
  ];
  for (const [dir, w, h] of splashes) {
    const targetDir = join(androidRes, dir);
    if (existsSync(targetDir)) {
      renderAuroraAsset(join(targetDir, "splash.png"), w, h, "splash");
    }
  }
  console.log("[generate-assets] Generated Android launcher icons & splash screens across all densities");
}
