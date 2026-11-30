import assert from 'node:assert';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const rootDir = path.resolve(__dirname, '..');

function loadIrdbModule(relPath) {
  const fullPath = path.join(rootDir, relPath);
  let code = fs.readFileSync(fullPath, 'utf-8');
  code = code.replace(/import\s+harmonyManufacturers\s+from\s+[^;]+;/, 'const harmonyManufacturers = [];');
  code = code.replace(/^import\s*\{\s*t(\s*,\s*tf)?\s*\}\s*from\s*[^;]+;/m,
    'const t = (k, fallback) => fallback ?? k; const tf = (k) => k;');
  code = code.replace(/export\s+(async\s+)?function\s+(\w+)/g, '$1function $2');
  code = code.replace(/export\s+const\s+(\w+)/g, 'var $1');
  code = code.replace(/export\s+let\s+(\w+)/g, 'var $1');
  const context = {
    console,
    fetch: globalThis.fetch,
    atob: globalThis.atob,
    Buffer: globalThis.Buffer,
    Uint8Array: globalThis.Uint8Array
  };
  vm.createContext(context);
  vm.runInContext(code, context);
  return context;
}

async function runTests() {
  const targets = ['android-app/src/irdb.js', 'frontend/src/utils/irdb.js'];

  for (const relPath of targets) {
    console.log(`Testing ${relPath}...`);
    const mod = loadIrdbModule(relPath);

    // 1. Test broadlinkToHarmonyRaw
    assert.strictEqual(typeof mod.broadlinkToHarmonyRaw, 'function', 'broadlinkToHarmonyRaw exported');
    const validBroadlinkB64 = 'JgB2AGs2Dg4NDw0pDQ4OKQ0ODQ8NDg4pDSkNDw0O';
    const rawOut = mod.broadlinkToHarmonyRaw(validBroadlinkB64);
    assert.ok(rawOut.length > 0, 'Broadlink decoded to non-empty raw string');
    assert.ok(rawOut.startsWith('F9470'), 'Raw string has correct frequency header');
    assert.ok(/^F[0-9A-F]+(P[0-9A-F]+S[0-9A-F]+)+$/.test(rawOut), 'Raw string matches Harmony timing format');

    // Invalid base64 or non-broadlink packet returns empty string
    assert.strictEqual(mod.broadlinkToHarmonyRaw(''), '');
    assert.strictEqual(mod.broadlinkToHarmonyRaw('AAAA'), '');

    // Helper to generate distinct valid Broadlink packets
    function makeBroadlink(pulse) {
      const buf = Buffer.from([0x26, 0x00, 0x06, 0x00, pulse, 15, 20, 15, 20, 15, 0x0d, 0x05, 0x00, 0x00, 0x00, 0x00]);
      return buf.toString('base64');
    }

    // 2. Test parseIrText with flat commands (Media Player style)
    const flatJson = JSON.stringify({
      manufacturer: 'TestBrand',
      supportedModels: ['Model1'],
      commands: {
        off: makeBroadlink(50),
        volumeUp: '0000 006d 0022 0002 0157 00ac 0015 0016 0015 0041'
      }
    });
    const flatRows = mod.parseIrText(flatJson, 'smartir', 'codes/media_player/1000.json');
    assert.strictEqual(flatRows.length, 2, 'Parsed 2 flat commands');
    assert.strictEqual(flatRows[0].name, 'Off');
    assert.strictEqual(flatRows[0].meta, 'Broadlink timing');
    assert.ok(flatRows[0].raw.startsWith('F9470'));
    assert.strictEqual(flatRows[1].name, 'VolumeUp');
    assert.strictEqual(flatRows[1].meta, 'Pronto timing');

    // 3. Test parseIrText with nested AC / Climate commands
    const climateJson = JSON.stringify({
      manufacturer: 'Fujitsu',
      supportedModels: ['AR-RBE1E'],
      commandsEncoding: 'Base64',
      commands: {
        off: makeBroadlink(10),
        cool: {
          auto: {
            '18': makeBroadlink(18),
            '19': makeBroadlink(19)
          },
          low: {
            '20': makeBroadlink(20)
          }
        },
        heat: {
          high: {
            '22': makeBroadlink(22)
          }
        }
      }
    });
    const climateRows = mod.parseIrText(climateJson, 'smartir', '1280.json');
    assert.strictEqual(climateRows.length, 5, 'Extracted all 5 nested AC commands');
    const names = [...climateRows.map(r => String(r.name))];
    assert.deepStrictEqual(names, ['Off', 'Cool Auto 18', 'Cool Auto 19', 'Cool Low 20', 'Heat High 22']);
    climateRows.forEach(r => {
      assert.strictEqual(r.meta, 'Broadlink timing');
      assert.ok(r.raw.startsWith('F9470'));
    });

    // 4. Test fetchIrdFile URL normalization
    let fetchedUrl = '';
    mod.fetch = async (url) => {
      fetchedUrl = String(url);
      return { ok: true, text: async () => 'mock content' };
    };

    // Test full direct URL is not prepended with Flipper CDN
    await mod.fetchIrdFile('https://raw.githubusercontent.com/smartHomeHub/SmartIR/master/codes/climate/1280.json', 'flipper');
    assert.strictEqual(fetchedUrl, 'https://raw.githubusercontent.com/smartHomeHub/SmartIR/master/codes/climate/1280.json');

    // Test github.com blob URL converted to raw.githubusercontent.com
    await mod.fetchIrdFile('https://github.com/smartHomeHub/SmartIR/blob/master/codes/climate/1280.json', 'smartir');
    assert.strictEqual(fetchedUrl, 'https://raw.githubusercontent.com/smartHomeHub/SmartIR/master/codes/climate/1280.json');

    // Test github.com raw refs heads URL converted to raw.githubusercontent.com
    await mod.fetchIrdFile('https://github.com/smartHomeHub/SmartIR/raw/refs/heads/master/codes/climate/1280.json', 'flipper');
    assert.strictEqual(fetchedUrl, 'https://raw.githubusercontent.com/smartHomeHub/SmartIR/master/codes/climate/1280.json');

    // Test smartir relative path: bare code number
    await mod.fetchIrdFile('1280', 'smartir');
    assert.strictEqual(fetchedUrl, 'https://raw.githubusercontent.com/smartHomeHub/SmartIR/master/codes/climate/1280.json');

    // Test smartir relative path: filename with .json
    await mod.fetchIrdFile('1280.json', 'smartir');
    assert.strictEqual(fetchedUrl, 'https://raw.githubusercontent.com/smartHomeHub/SmartIR/master/codes/climate/1280.json');

    // Test smartir relative path: climate subfolder
    await mod.fetchIrdFile('climate/1280.json', 'smartir');
    assert.strictEqual(fetchedUrl, 'https://raw.githubusercontent.com/smartHomeHub/SmartIR/master/codes/climate/1280.json');

    // Test flipper relative path
    await mod.fetchIrdFile('Air_Conditioner/Samsung.ir', 'flipper');
    assert.strictEqual(fetchedUrl, mod.FLIPPER_BASE + 'Air_Conditioner/Samsung.ir');

    // 5. Test SmartIR docs-based indexing & brand search
    mod.fetch = globalThis.fetch;
    const entries = await mod.loadIrdSource('smartir');
    assert.ok(entries.length > 100, `Loaded ${entries.length} SmartIR entries`);
    const fujitsuMatches = mod.rankIrdEntries(entries, 'fujitsu');
    assert.ok(fujitsuMatches.length > 0, 'Found Fujitsu entries in SmartIR search');
    assert.ok(fujitsuMatches.some(m => m.path === 'codes/climate/1280.json'), 'Found codes/climate/1280.json for Fujitsu');
  }

  console.log('✓ All SmartIR import and search tests passed successfully for both modules.');
}

await runTests();
