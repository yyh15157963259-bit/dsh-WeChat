import fs from 'node:fs';
import path from 'node:path';

const root = path.resolve(import.meta.dirname, '..');
const ignored = new Set(['.git', 'node_modules', '__pycache__', 'state', 'logs', 'outputs', 'work']);
const forbiddenNames = [
  /(^|[\\/])config[\\/]wechatagent\.json$/i,
  /(^|[\\/])config[\\/]owner-task-intents\.json$/i,
  /token.*\.txt$/i,
  /\.pem$/i,
  /\.key$/i,
  /\.sqlite(?:3)?$/i,
  /\.jsonl$/i,
  /\.(?:exe|dll|pdb|obj|pyc)$/i,
  /\.bak(?:-|$)/i,
];
const secretPatterns = [
  /-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----/,
  /\bgh[pousr]_[A-Za-z0-9]{30,}\b/,
  /\bgithub_pat_[A-Za-z0-9_]{30,}\b/,
  /\bsk-[A-Za-z0-9_-]{20,}\b/,
  /\bBearer\s+[A-Za-z0-9._-]{24,}\b/,
];
const privatePatterns = [
  /C:[\\/]Users[\\/]123/i,
  /F:[\\/]dsh/i,
  /\bwxid_(?!fixture(?:[_a-z0-9]*)?\b)[a-z0-9_]{12,}\b/i,
];

const failures = [];
function walk(folder) {
  for (const entry of fs.readdirSync(folder, { withFileTypes: true })) {
    if (ignored.has(entry.name)) continue;
    const file = path.join(folder, entry.name);
    if (entry.isDirectory()) {
      walk(file);
      continue;
    }
    const relative = path.relative(root, file);
    if (forbiddenNames.some(pattern => pattern.test(relative))) {
      failures.push(`${relative}: forbidden runtime or binary file`);
      continue;
    }
    if (fs.statSync(file).size > 2 * 1024 * 1024) {
      failures.push(`${relative}: file exceeds 2 MiB`);
      continue;
    }
    let text;
    try {
      text = fs.readFileSync(file, 'utf8');
    } catch {
      failures.push(`${relative}: not valid UTF-8 text`);
      continue;
    }
    if (secretPatterns.some(pattern => pattern.test(text))) failures.push(`${relative}: secret-like value`);
    if (privatePatterns.some(pattern => pattern.test(text))) failures.push(`${relative}: local private value`);
  }
}

walk(root);
if (failures.length) {
  console.error(failures.join('\n'));
  process.exitCode = 1;
} else {
  console.log('Open-source package check passed.');
}
