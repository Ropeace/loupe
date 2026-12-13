// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// The Install page's packages: copies a firmware build's three packages into the site and writes
// firmware/packages.json beside them (each package's model, identity, size and SHA-256, the build's version and commit),
// with the licences the packages need (GPL-3.0; Apache-2.0 for the JieLi SDK files they carry).
//
//   node tools/site_packages.mjs <the build's packages folder> <site folder> <commit> [date]
import { createHash } from 'node:crypto';
import { copyFileSync, existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { productOf } from '../web/fm1pkg.js';

const [src, site, commit = '', date = new Date().toISOString()] = process.argv.slice(2);
if (!src || !site) {
  console.error('usage: node tools/site_packages.mjs <packages folder> <site folder> <commit> [date]');
  process.exit(2);
}
// the models in the order the page lists them; tested: Loupe has run on one (the others are built, not tried yet)
const FILES = [
  { file: 'loupe-smk37-elite.fwsc', model: 'SMK-37 Elite', tested: true },
  { file: 'loupe-smk37-pro.fwsc', model: 'SMK-37 Pro', tested: false },
  { file: 'loupe-smk37-mke.fwsc', model: 'MKE-P37', tested: false },
];
// (the build's "packages" download keeps the packages under build/, beside SHA256SUMS)
const from = (f) => [join(src, f), join(src, 'build', f)].find((p) => existsSync(p)) || join(src, f);
const out = join(site, 'firmware');
mkdirSync(out, { recursive: true });
const packages = [];
let version = null;
for (const f of FILES) {
  const bytes = readFileSync(from(f.file));
  const product = productOf(bytes);
  if (!product || product.split('_')[0] !== f.model) throw new Error(`${f.file}: identity ${product}, not ${f.model}`);
  const v = parseInt(product.split('_')[1], 10);
  if (version !== null && v !== version) throw new Error(`${f.file}: version ${v}, the others ${version}`);
  version = v;
  copyFileSync(from(f.file), join(out, f.file));
  packages.push({ model: f.model, product, file: f.file, size: bytes.length,
    sha256: createHash('sha256').update(bytes).digest('hex'), tested: f.tested });
}
// 800: a development build; 8XY: release X.Y (build.sh --release X.Y)
const name = version === 800 ? 'DEV' : `${Math.floor(version / 10) % 10}.${version % 10}`;
const here = new URL('..', import.meta.url).pathname;
copyFileSync(join(here, 'LICENSE'), join(out, 'LICENSE'));
copyFileSync(join(here, 'LICENSES/Apache-2.0.txt'), join(out, 'Apache-2.0.txt'));
writeFileSync(join(out, 'packages.json'), JSON.stringify({ version: name, commit, date, packages }, null, 2) + '\n');
console.log(`firmware/: Loupe ${name} (${commit.slice(0, 7)}), ${packages.map((p) => p.product).join(', ')}`);
