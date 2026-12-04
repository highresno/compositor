// Renders the app icon from its SVG sources into the PNGs and the Windows .ico the build uses.
//   node tools/icon/build_icons.cjs
// Needs Node and Playwright with Chromium (npm i -g playwright && npx playwright install chromium).
// Sources: resources/brand/icon/app-icon.svg (64 px and up) and app-icon-small.svg (48 px and down).
// The outputs are committed, so building the app never needs this script; run it after editing an SVG.
const { chromium } = require('playwright');
const fs = require('fs');
const path = require('path');

const iconDir = path.join(__dirname, '..', '..', 'resources', 'brand', 'icon');
const pngSizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256, 512, 1024];
const icoSizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256];
const sourceFor = (size) => path.join(iconDir, size <= 48 ? 'app-icon-small.svg' : 'app-icon.svg');

// An .ico whose images are all PNG, which Windows reads from Vista on.
function writeIco(file, images) {
    const header = Buffer.alloc(6 + 16 * images.length);
    header.writeUInt16LE(0, 0);
    header.writeUInt16LE(1, 2);
    header.writeUInt16LE(images.length, 4);
    let offset = header.length;
    images.forEach(({ size, data }, i) => {
        const e = 6 + 16 * i;
        header.writeUInt8(size >= 256 ? 0 : size, e);
        header.writeUInt8(size >= 256 ? 0 : size, e + 1);
        header.writeUInt8(0, e + 2);
        header.writeUInt8(0, e + 3);
        header.writeUInt16LE(1, e + 4);
        header.writeUInt16LE(32, e + 6);
        header.writeUInt32LE(data.length, e + 8);
        header.writeUInt32LE(offset, e + 12);
        offset += data.length;
    });
    fs.writeFileSync(file, Buffer.concat([header, ...images.map((im) => im.data)]));
}

(async () => {
    const browser = await chromium.launch();
    const page = await browser.newPage();
    const pngDir = path.join(iconDir, 'png');
    fs.mkdirSync(pngDir, { recursive: true });
    const rendered = {};
    for (const size of pngSizes) {
        const svg = fs.readFileSync(sourceFor(size), 'utf8').replace('width="1024" height="1024"', `width="${size}" height="${size}"`);
        await page.setViewportSize({ width: size, height: size });
        await page.setContent(`<html><body style="margin:0;background:transparent">${svg}</body></html>`);
        rendered[size] = await page.locator('svg').screenshot({ omitBackground: true });
        fs.writeFileSync(path.join(pngDir, `app-icon-${size}.png`), rendered[size]);
    }
    await browser.close();
    writeIco(path.join(iconDir, 'app.ico'), icoSizes.map((size) => ({ size, data: rendered[size] })));
    console.log(`Wrote ${pngSizes.length} PNGs and app.ico to ${iconDir}`);
})();
