#!/usr/bin/env node

import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { basename, extname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = resolve(fileURLToPath(new URL('..', import.meta.url)));
const failures = [];
const forbiddenPaths = [
    'Tools/generate_fa_tone_catalog.mjs',
    'private-catalog',
];

for (const relative of forbiddenPaths) {
    if (existsSync(join(root, relative)))
        failures.push(`forbidden public path exists: ${relative}`);
}

function walk(directory)
{
    for (const entry of readdirSync(directory, { withFileTypes: true })) {
        if (['.git', '.tools', 'build', 'build-core'].includes(entry.name)
            || entry.name.startsWith('build-'))
            continue;

        const path = join(directory, entry.name);
        if (entry.isDirectory()) {
            walk(path);
            continue;
        }

        const lowerName = entry.name.toLowerCase();
        if (extname(lowerName) === '.pdf')
            failures.push(`PDF must not be distributed: ${path}`);
        if (lowerName === 'tones.csv')
            failures.push(`private tone overlay must not be distributed: ${path}`);
    }
}

walk(root);

const catalogPath = join(root, 'Source', 'Core', 'FaToneCatalog.cpp');
if (!existsSync(catalogPath)) {
    failures.push('public numeric tone catalog is missing');
} else {
    const catalog = readFileSync(catalogPath, 'utf8');
    if (statSync(catalogPath).size > 100_000)
        failures.push('tone catalog is unexpectedly large; check for embedded name tables');
    if (!catalog.includes('buildGenericCatalog'))
        failures.push('tone catalog is not the expected generated numeric implementation');
    if (catalog.includes('kFactoryTones'))
        failures.push('explicit factory-name table marker found');
}

if (failures.length > 0) {
    for (const failure of failures)
        process.stderr.write(`ERROR: ${failure}\n`);
    process.exit(1);
}

process.stdout.write(`Public-tree check passed for ${basename(root)}.\n`);
