// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Marius Tarceatu (Loupe)
// The Install page's packages: copies a firmware build's three packages into the site and writes packages.json beside
// them (each package's model, identity, size and SHA-256, the build's version and commit), with the licences the
// packages need (GPL-3.0; Apache-2.0 for the JieLi SDK files they carry).
//
//   node tools/site_packages.mjs <the build's packages folder> <site folder> <commit> [date] [--dir D] [--tag vX.Y]
//
// Into <site>/firmware/, or <site>/firmware/D/ with --dir (the pages workflow: the newest release in firmware/, the
// newest build of main in firmware/dev/). A development build's packages are loupe-smk37-<model>.fwsc (identity _800,
// version "DEV"); a release's are loupe-smk37-<model>-X.Y[-beta].fwsc (identity _8XY, version "X.Y beta"), and --tag
// names its GitHub release.
import { createHash } from 'node:crypto';
import { copyFileSync, existsSync, mkdirSync, readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { basename, join } from 'node:path';
import { productOf } from '../web/fm1pkg.js';

const args = process.argv.slice(2), opt = {};
for (const k of ['--dir', '--tag']) {
  const i = args.indexOf(k);
  if (i >= 0) { opt[k.slice(2)] = args[i + 1]; args.splice(i, 2); }
}
const [src, site, commit = '', date = new Date().toISOString()] = args;
if (!src || !site) {
  console.error('usage: node tools/site_packages.mjs <packages folder> <site folder> <commit> [date] [--dir D] [--tag vX.Y]');
  process.exit(2);
}
// the models in the order the page lists them; tested: Loupe has run on one (the others are built, not tried yet)
const FILES = [
  { name: 'elite', model: 'SMK-37 Elite', tested: true },
  { name: 'pro', model: 'SMK-37 Pro', tested: false },
  { name: 'mke', model: 'MKE-P37', tested: false },
];
// (the build's "packages" download keeps the packages under build/, beside SHA256SUMS; a release's download doesn't)
const dirs = [src, join(src, 'build')].filter((d) => existsSync(d));
const RE = (name) => new RegExp(`^loupe-smk37-${name}(?:-(\\d\\.\\d(?:\\.\\d){0,2}(?:-[A-Za-z0-9]+)?))?\\.fwsc$`);
function find(f) {
  const hits = dirs.flatMap((d) => readdirSync(d).filter((n) => RE(f.name).test(n)).map((n) => join(d, n)));
  if (hits.length !== 1) throw new Error(`loupe-smk37-${f.name}*.fwsc: ${hits.length ? hits.join(', ') : 'not found'} in ${src}`);
  return hits[0];
}
const out = join(site, 'firmware', opt.dir || '');
mkdirSync(out, { recursive: true });
const packages = [];
let version = null, release = null;
for (const f of FILES) {
  const path = find(f), file = basename(path), rel = RE(f.name).exec(file)[1] || null;
  if (version !== null && rel !== release) throw new Error(`${file}: release ${rel}, the others ${release}`);
  release = rel;
  const bytes = readFileSync(path);
  const product = productOf(bytes);
  if (!product || product.split('_')[0] !== f.model) throw new Error(`${file}: identity ${product}, not ${f.model}`);
  const v = parseInt(product.split('_')[1], 10);
  if (version !== null && v !== version) throw new Error(`${file}: version ${v}, the others ${version}`);
  const want = rel ? 800 + 10 * Number(rel[0]) + Number(rel[2]) : 800;
  if (v !== want) throw new Error(`${file}: identity ${product}, not _${want}`);
  version = v;
  copyFileSync(path, join(out, file));
  packages.push({ model: f.model, product, file, size: bytes.length,
    sha256: createHash('sha256').update(bytes).digest('hex'), tested: f.tested });
}
// 800: a development build; 8XY: release X.Y (build.sh --release X.Y, or X.Y-beta: "X.Y beta")
const name = release ? release.replace('-', ' ') : 'DEV';
const here = new URL('..', import.meta.url).pathname;
copyFileSync(join(here, 'LICENSE'), join(out, 'LICENSE'));
copyFileSync(join(here, 'LICENSES/Apache-2.0.txt'), join(out, 'Apache-2.0.txt'));
const manifest = { version: name, ...(opt.tag ? { tag: opt.tag } : {}), commit, date, packages };
writeFileSync(join(out, 'packages.json'), JSON.stringify(manifest, null, 2) + '\n');
console.log(`${join('firmware', opt.dir || '')}/: Loupe ${name} (${commit.slice(0, 7)}), ${packages.map((p) => p.product).join(', ')}`);
