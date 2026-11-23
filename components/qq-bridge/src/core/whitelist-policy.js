export const WHITELIST_MODES = Object.freeze(['all', 'explicit', 'none']);

export function normalizeWhitelistMode(whitelist) {
  const mode = String(whitelist?.mode ?? 'explicit').trim().toLowerCase();
  return WHITELIST_MODES.includes(mode) ? mode : 'explicit';
}

export function whitelistIds(whitelist, kind) {
  const values = kind === 'group' ? whitelist?.groups : whitelist?.private;
  return Array.isArray(values) ? values.map(String) : [];
}

export function allowsConversation(whitelist, kind, target) {
  if (!['group', 'private'].includes(kind)) return false;
  const id = String(target ?? '').trim();
  if (!/^[1-9]\d*$/.test(id) || !Number.isSafeInteger(Number(id))) return false;
  const mode = normalizeWhitelistMode(whitelist);
  if (mode === 'none') return false;
  if (mode === 'all') return true;
  return whitelistIds(whitelist, kind).includes(id);
}

export function whitelistSummary(whitelist) {
  const mode = normalizeWhitelistMode(whitelist);
  return {
    mode,
    privateCount: whitelistIds(whitelist, 'private').length,
    groupCount: whitelistIds(whitelist, 'group').length,
    allPrivate: mode === 'all',
    allGroups: mode === 'all',
  };
}
