#!/usr/bin/env node
/*
 * Dump a vscode-textmate oracle for one golden fixture.
 *
 * The build and the tests do not use this tool.  It runs on the Node that
 * ships inside VS Code: the bundled vscode-textmate and vscode-oniguruma
 * are loaded from the VS Code resources, so no npm install is needed.
 *
 * Usage (macOS):
 *   BRED4_VSCODE_APP="/Applications/Visual Studio Code.app" \
 *   ELECTRON_RUN_AS_NODE=1 \
 *     "/Applications/Visual Studio Code.app/Contents/MacOS/Code" \
 *     tools/gen_lex_a_oracle.js --grammars tools/grammars \
 *     --source tests/assets/lex_a/src/corpus/swift.swift \
 *     --scope source.swift \
 *     --out tests/assets/lex_a/oracle/swift.swift.oracle.json
 *
 * The output matches the checked-in dumps: one entry per source line
 * including the trailing empty line, tokens as [start, end, scopes] in
 * UTF-16 units.
 */

'use strict';

const fs = require('fs');
const path = require('path');

const SCOPE_ALIASES = {
    'text.html.derivative': 'text.html.basic',
};

function fail(message) {
    console.error(message);
    process.exit(2);
}

function parseArgs(argv) {
    const out = {};
    for (let i = 0; i < argv.length; i += 2) {
        const key = argv[i];
        const value = argv[i + 1];
        if (!key.startsWith('--') || value === undefined) fail('bad arguments');
        out[key.slice(2)] = value;
    }
    for (const key of ['grammars', 'source', 'scope', 'out']) {
        if (!out[key]) fail('missing --' + key);
    }
    return out;
}

function resourcesDir() {
    const override = process.env.BRED4_VSCODE_APP;
    const candidates = override ? [override] :
        process.platform === 'darwin' ? ['/Applications/Visual Studio Code.app'] :
        process.platform === 'win32' ? [
            path.join(process.env.LOCALAPPDATA || '', 'Programs', 'Microsoft VS Code'),
            path.join(process.env.ProgramFiles || '', 'Microsoft VS Code'),
        ] : ['/usr/share/code', '/usr/lib/code'];
    for (const app of candidates) {
        for (const dir of [path.join(app, 'Contents/Resources/app'),
                           path.join(app, 'resources/app'), app]) {
            if (fs.existsSync(path.join(dir, 'node_modules.asar', 'vscode-textmate'))) {
                return dir;
            }
        }
    }
    fail('VS Code resources not found; set BRED4_VSCODE_APP');
}

function loadGrammars(root) {
    const byScope = new Map();
    for (const dir of fs.readdirSync(root).sort()) {
        const full = path.join(root, dir);
        if (!fs.statSync(full).isDirectory()) continue;
        for (const name of fs.readdirSync(full).sort()) {
            if (!name.endsWith('.tmLanguage.json')) continue;
            const file = path.join(full, name);
            const text = fs.readFileSync(file, 'utf8');
            let doc;
            try {
                doc = JSON.parse(text);
            } catch (e) {
                console.error('skip ' + file + ': ' + e.message);
                continue;
            }
            if (doc.scopeName && !byScope.has(doc.scopeName)) {
                byScope.set(doc.scopeName, {file, text});
            }
        }
    }
    return byScope;
}

async function main() {
    const args = parseArgs(process.argv.slice(2));
    const resources = resourcesDir();
    const tm = require(path.join(resources, 'node_modules.asar', 'vscode-textmate'));
    const onig = require(path.join(resources, 'node_modules.asar', 'vscode-oniguruma'));

    const wasm = fs.readFileSync(path.join(resources,
        'node_modules.asar.unpacked/vscode-oniguruma/release/onig.wasm'));
    await onig.loadWASM(wasm.buffer.slice(wasm.byteOffset,
                                           wasm.byteOffset + wasm.byteLength));

    const grammars = loadGrammars(path.resolve(args.grammars));
    const registry = new tm.Registry({
        onigLib: Promise.resolve({
            createOnigScanner: (patterns) => new onig.OnigScanner(patterns),
            createOnigString: (s) => new onig.OnigString(s),
        }),
        loadGrammar: async (scope) => {
            const key = SCOPE_ALIASES[scope] || scope;
            const found = grammars.get(key);
            return found ? tm.parseRawGrammar(found.text, found.file) : null;
        },
    });
    const grammar = await registry.loadGrammar(args.scope);
    if (!grammar) fail('grammar load failed: ' + args.scope);

    let text = fs.readFileSync(path.resolve(args.source), 'utf8');
    const lines = text.split('\n').map((s) => s.endsWith('\r') ? s.slice(0, -1) : s);
    const out = [];
    let state = tm.INITIAL;
    for (const line of lines) {
        const result = grammar.tokenizeLine(line, state);
        const tokens = [];
        for (let i = 0; i < result.tokens.length; i++) {
            const t = result.tokens[i];
            const end = i + 1 < result.tokens.length
                ? result.tokens[i + 1].startIndex : line.length;
            if (end > t.startIndex) tokens.push([t.startIndex, end, t.scopes]);
        }
        out.push({text: line, tokens});
        state = result.ruleStack;
    }
    fs.writeFileSync(args.out, JSON.stringify({
        file: path.resolve(args.source),
        scope: args.scope,
        lines: out,
    }));
    console.log('wrote ' + args.out + ': ' + out.length + ' lines');
}

main().catch((e) => {
    console.error(e.stack || e);
    process.exit(1);
});
