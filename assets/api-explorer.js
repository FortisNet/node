import { element, readJson, sameOriginRead } from './node-ui.js';

(() => {
  const maxResponseBytes = 128 * 1024;
  let modelRequest;
  function loadModel() {
    modelRequest ??= readJson('/assets/api-explorer.json').catch(error => {
      modelRequest = undefined;
      throw error;
    });
    return modelRequest;
  }

  function appendJson(parent, title, value) {
    const details = element('details');
    details.append(element('summary', title), element('pre', JSON.stringify(value, null, 2)));
    parent.append(details);
  }

  function appendSchemas(parent, operation, components) {
    const groups = element('div', undefined, 'api-schemas');
    appendJson(groups, 'Request parameters', operation.parameters);
    if (operation.requestBody) appendJson(groups, 'Request body', operation.requestBody);
    appendJson(groups, 'Responses by status', operation.responses);
    const seen = new Set();
    function follow(value) {
      if (!value || typeof value !== 'object') return;
      const reference = /^#\/components\/([^/]+)\/([^/]+)$/.exec(value.$ref);
      if (reference && !seen.has(value.$ref)) {
        seen.add(value.$ref);
        const [, group, name] = reference;
        if (Object.hasOwn(components[group] ?? {}, name)) {
          const component = components[group][name];
          appendJson(groups, name, component);
          follow(component);
        }
      }
      Object.values(value).forEach(follow);
    }
    follow(operation.parameters);
    follow(operation.requestBody);
    follow(operation.responses);
    parent.append(groups);
  }

  function requestUrl(operation, fields) {
    let path = operation.path;
    const query = new URLSearchParams();
    if (!/^\/(?!\/)[A-Za-z0-9._/{}-]*$/.test(path)) throw new Error('Invalid API path.');
    for (const [parameter, field] of fields) {
      const value = field.value;
      if (!value && parameter.in === 'query') continue;
      if (parameter.in === 'path') {
        if (!value || value === '.' || value === '..' || /[/\\\x00-\x1f\x7f]/.test(value)) {
          throw new Error(`Enter a single path segment for ${parameter.name}.`);
        }
        path = path.replace(`{${parameter.name}}`, encodeURIComponent(value));
      } else {
        query.append(parameter.name, value);
      }
    }
    if (/[{}]/.test(path)) throw new Error('Fill in the path parameters.');
    const url = new URL(path, location.origin);
    if (url.origin !== location.origin || url.pathname !== path) throw new Error('Invalid API path.');
    url.search = query.toString();
    return url;
  }

  async function readPreview(response) {
    if (!response.body) return '(No response body)';
    const reader = response.body.getReader();
    const decoder = new TextDecoder();
    let length = 0;
    let text = '';
    let truncated = false;
    try {
      for (;;) {
        const {done, value} = await reader.read();
        if (done) break;
        const remaining = maxResponseBytes - length;
        text += decoder.decode(value.subarray(0, remaining), {stream: true});
        length += value.length;
        if (length > maxResponseBytes) {
          truncated = true;
          await reader.cancel();
          break;
        }
      }
    } finally {
      reader.releaseLock();
    }
    text += decoder.decode();
    const type = response.headers.get('content-type')?.split(';')[0] ?? '';
    if (!truncated && (type === 'application/json' || type.endsWith('+json'))) {
      try { return JSON.stringify(JSON.parse(text), null, 2); }
      catch (error) {
        if (!(error instanceof SyntaxError)) throw error;
      }
    }
    return truncated ? text + '\n… preview truncated at 128 KiB' : text || '(No response body)';
  }

  function appendRunner(parent, operation, dialog) {
    const form = element('form', undefined, 'api-request');
    const fields = operation.parameters.map(parameter => {
      const label = element('label', `${parameter.name} (${parameter.in}${parameter.required ? ', required' : ''})`);
      const field = element('input');
      field.required = parameter.required || parameter.in === 'path';
      field.maxLength = 512;
      field.autocomplete = 'off';
      const example = parameter.example ?? parameter.schema?.example;
      if (example !== undefined) field.placeholder = String(example);
      label.append(field);
      form.append(label);
      if (parameter.description) form.append(element('small', parameter.description));
      return [parameter, field];
    });
    const submit = element('button', 'Send request', 'api-button');
    submit.type = 'submit';
    const status = element('p', undefined, 'api-result-status');
    status.setAttribute('role', 'status');
    const output = element('pre');
    output.hidden = true;
    form.append(submit, status, output);
    form.addEventListener('submit', async event => {
      event.preventDefault();
      if (submit.disabled) return;
      output.hidden = true;
      output.textContent = '';
      const controller = new AbortController();
      const abort = () => controller.abort();
      const timeout = setTimeout(abort, 15000);
      dialog.addEventListener('close', abort, {once: true});
      submit.disabled = true;
      try {
        if (operation.security !== 'public' || !['GET', 'HEAD'].includes(operation.method)) {
          throw new Error('Only public reads can run here.');
        }
        const url = requestUrl(operation, fields);
        status.textContent = `${operation.method} ${url.pathname}${url.search}…`;
        const response = await fetch(url, {...sameOriginRead, method: operation.method,
          headers: {Accept: 'application/json, text/plain;q=0.9, */*;q=0.1'},
          signal: controller.signal});
        status.textContent = `HTTP ${response.status}${response.statusText ? ' ' + response.statusText : ''}`;
        const type = response.headers.get('content-type') ?? '';
        const textual = /^(?:text\/|application\/(?:json|yaml|xml|[^;]+\+json)(?:;|$))/.test(type);
        if (response.body && type && !textual) {
          await response.body.cancel();
          output.textContent = `Binary response (${type}).`;
        } else {
          output.textContent = await readPreview(response);
        }
        output.hidden = false;
      } catch (error) {
        status.textContent = controller.signal.aborted ? 'Request cancelled or timed out.' : error.message;
      } finally {
        clearTimeout(timeout);
        dialog.removeEventListener('close', abort);
        submit.disabled = false;
      }
    });
    parent.append(form);
  }

  function operationDialog() {
    const dialog = element('dialog', undefined, 'api-dialog');
    const body = element('div', undefined, 'api-dialog-body');
    const header = element('div', undefined, 'api-dialog-header');
    const title = element('h2');
    title.id = 'api-operation-title';
    dialog.setAttribute('aria-labelledby', title.id);
    const close = element('button', 'Close', 'api-button');
    close.type = 'button';
    close.autofocus = true;
    close.addEventListener('click', () => dialog.close());
    header.append(title, close);
    dialog.append(header, body);
    document.body.append(dialog);
    const viewport = window.visualViewport;
    let opener;
    function fitViewport() {
      if (!viewport || viewport.scale !== 1) {
        dialog.style.removeProperty('--api-viewport-height');
        dialog.style.removeProperty('--api-viewport-top');
        return;
      }
      dialog.style.setProperty('--api-viewport-height', `${viewport.height}px`);
      dialog.style.setProperty('--api-viewport-top', `${viewport.offsetTop}px`);
    }
    dialog.addEventListener('close', () => {
      viewport?.removeEventListener('resize', fitViewport);
      viewport?.removeEventListener('scroll', fitViewport);
      opener?.focus({ preventScroll: true });
    });

    return (trigger, operation, components, available = true) => {
      if (dialog.open) return;
      opener = trigger;
      title.textContent = operation.summary || operation.path;
      const route = element('p', undefined, 'api-route');
      route.append(element('code', operation.method + ' ' + operation.path));
      body.replaceChildren(route);
      if (operation.description) body.append(element('p', operation.description, 'api-description'));
      appendSchemas(body, operation, components);
      if (!available) body.append(element('p', 'This operation is unavailable on this node.'));
      else if (operation.runnable) appendRunner(body, operation, dialog);
      else body.append(element('p', operation.security === 'public'
        ? 'This operation has no browser runner.'
        : `This operation requires client credentials (${operation.security}).`));
      dialog.showModal();
      body.scrollTop = 0;
      fitViewport();
      viewport?.addEventListener('resize', fitViewport);
      viewport?.addEventListener('scroll', fitViewport);
    };
  }
  let showOperation;
  const openOperation = (...args) => (showOperation ??= operationDialog())(...args);

  function bindSearch() {
    document.getElementById('search').addEventListener('input', event => {
      const query = event.target.value.trim().toLowerCase();
      document.querySelectorAll('[data-search]').forEach(element => {
        element.hidden = !element.dataset.search.includes(query);
      });
    });
  }

  function mountDocs() {
    bindSearch();
    let availability;
    document.querySelectorAll('[data-api-try]').forEach(button => {
      button.hidden = false;
      button.addEventListener('click', async () => {
        button.disabled = true;
        try {
          const model = await loadModel();
          const operation = model.operations[button.closest('article').id];
          const service = operation.service;
          if (service) {
            availability ??= readJson('/api/v1').then(list => new Map(
              list.services.map(({ id, enabled }) => [id, enabled]))).catch(error => {
              availability = undefined;
              throw error;
            });
          }
          const enabled = service ? (await availability).get(service) !== false : true;
          openOperation(button, operation, model.components, enabled);
          button.textContent = 'Try request';
        } catch (error) {
          button.textContent = 'Retry loading request';
        } finally {
          button.disabled = false;
        }
      });
    });
  }

  async function mountService(sidebar) {
    const menu = sidebar.querySelector('details');
    if (matchMedia('(max-width: 980px)').matches && location.hash !== '#' + sidebar.id) menu.open = false;
    document.querySelector('[data-open-api]')?.addEventListener('click', () => { menu.open = true; });
    const state = sidebar.querySelector('[data-api-status]');
    const id = sidebar.dataset.apiService;
    try {
      const live = await readJson('/api/v1/' + encodeURIComponent(id));
      if (!live.enabled) {
        state.textContent = 'Service disabled.';
        return;
      }
      const model = await loadModel();
      const registered = new Set(live.operations.map(({method, path}) => method + ' ' + path));
      const list = element('ul', undefined, 'api-operation-list');
      for (const operation of Object.values(model.operations)) {
        const {method, path} = operation;
        if (operation.service !== id || (!operation.preview && !registered.has(method + ' ' + path))) continue;
        const item = element('li');
        const button = element('button', undefined, 'api-operation');
        button.type = 'button';
        button.append(element('span', method, 'api-method'), element('span', operation.summary || path),
                      element('code', path));
        button.addEventListener('click', () => openOperation(button, operation, model.components));
        item.append(button);
        list.append(item);
      }
      if (list.childElementCount) state.replaceWith(list);
      else state.textContent = 'No operations are available on this node.';
    } catch (error) {
      state.textContent = 'Could not load available operations.';
    }
  }

  const sidebar = document.querySelector('[data-api-service]');
  if (sidebar) mountService(sidebar);
  if (document.body.hasAttribute('data-api-docs')) mountDocs();
})();
