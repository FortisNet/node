export const sameOriginRead = { credentials: 'omit', redirect: 'error', mode: 'same-origin' };

export function element(tag, text, className) {
  const node = document.createElement(tag);
  if (text != null) node.textContent = text;
  if (className) node.className = className;
  return node;
}

export async function readJson(path, { signal, cache } = {}) {
  const response = await fetch(path, { ...sameOriginRead, signal, cache, headers: { Accept: 'application/json' } });
  if (!response.ok) throw new Error(`HTTP ${response.status}`);
  return response.json();
}
