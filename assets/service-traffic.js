import { element, readJson } from './node-ui.js';

(() => {
  const bucketMs = 300000;
  const number = new Intl.NumberFormat(undefined, { maximumFractionDigits: 1 });
  const time = new Intl.DateTimeFormat(undefined, { hour: '2-digit', minute: '2-digit' });
  const dateTime = new Intl.DateTimeFormat(undefined, {
    month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit', timeZoneName: 'short',
  });
  const requests = (bucket) => bucket.ok + bucket.error + bucket.other;
  const avg = (value, count) => count ? number.format(value / count) : '—';
  const perRequest = (bucket, field) => requests(bucket) ? bucket[field] / requests(bucket) : 0;
  const metrics = {
    requests: { title: 'Requests', stacked: true, series: [
      ['2xx', '#65dcb3', (b) => b.ok], ['4xx / 5xx', '#ff8b94', (b) => b.error],
      ['Other HTTP', '#92aeeb', (b) => b.other],
    ] },
    size: { title: 'Average body size', series: [
      ['Request (B)', '#92aeeb', (b) => perRequest(b, 'requestBodyBytes')],
      ['Response (B)', '#65dcb3', (b) => perRequest(b, 'responseBodyBytes')],
    ] },
    duration: { title: 'Average duration', series: [
      ['Milliseconds', '#92aeeb', (b) => perRequest(b, 'durationUs') / 1000],
    ] },
    cache: { title: 'Reported cache hits and misses', stacked: true, series: [
      ['Cache hits', '#65dcb3', (b) => b.cacheHits], ['Cache misses', '#ff8b94', (b) => b.cacheMisses],
    ] },
    rows: { title: 'Reported cached rows served', series: [
      ['Cached rows', '#65dcb3', (b) => b.cachedRowsServed],
    ] },
  };

  function addSelect(parent, caption, items) {
    const label = element('label', caption);
    const select = document.createElement('select');
    items.forEach(([value, title]) => select.add(new Option(title, value)));
    label.append(select);
    parent.append(label);
    return select;
  }

  function codes(bucket) {
    const entries = Object.entries(bucket.errorCodes).map(([code, count]) => `${code} × ${number.format(count)}`);
    if (bucket.otherErrorCodes) entries.push(`Other × ${number.format(bucket.otherErrorCodes)}`);
    return entries.join(', ') || '—';
  }

  function draw(canvas, buckets, selected, metric) {
    const width = canvas.clientWidth;
    const height = canvas.clientHeight;
    if (!width || !height || !buckets.length) return;
    const scale = window.devicePixelRatio || 1;
    canvas.width = Math.round(width * scale);
    canvas.height = Math.round(height * scale);
    const ctx = canvas.getContext('2d');
    if (!ctx) return;
    ctx.scale(scale, scale);
    const values = buckets.map((bucket) => metric.series.map(([, , measure]) => measure(bucket)));
    const max = Math.max(1, ...values.map((items) => metric.stacked
      ? items.reduce((sum, value) => sum + value, 0) : Math.max(...items)));
    const left = Math.min(58, width / 4);
    const top = 14;
    const bottom = height - 27;
    const plot = width - left - 12;
    const step = plot / buckets.length;
    const ticks = max === 1 ? [0, 1] : [0, max / 2, max];
    ctx.font = '11px system-ui';
    ctx.fillStyle = '#c3cee1';
    ctx.textAlign = 'right';
    for (const tick of ticks) {
      const y = bottom - (tick / max) * (bottom - top);
      ctx.fillText(number.format(tick), left - 6, y + 4);
      ctx.fillStyle = '#35445d';
      ctx.fillRect(left, y, plot, 1);
      ctx.fillStyle = '#c3cee1';
    }
    values.forEach((items, index) => {
      const x = left + index * step;
      let y = bottom;
      const groupWidth = metric.stacked ? step : step / items.length;
      items.forEach((value, item) => {
        const size = (value / max) * (bottom - top);
        y = metric.stacked ? y - size : bottom - size;
        const barX = metric.stacked ? x : x + groupWidth * item;
        if (size) {
          ctx.fillStyle = metric.series[item][1];
          ctx.fillRect(barX, y, Math.max(.75, groupWidth - 1), Math.max(1, size));
        }
      });
      if (index === selected) {
        ctx.fillStyle = '#fff';
        ctx.fillRect(x, top, 1, bottom - top);
      }
    });
    ctx.fillStyle = '#c3cee1';
    ctx.textAlign = 'left';
    ctx.fillText(time.format(buckets[0].startMs), left, height - 7);
    ctx.textAlign = 'right';
    ctx.fillText(time.format(buckets.at(-1).startMs), width - 12, height - 7);
  }

  function summarize(container, buckets) {
    const total = { requests: 0, error: 0, requestBodyBytes: 0, responseBodyBytes: 0, durationUs: 0,
      cacheHits: 0, cacheMisses: 0, cachedRowsServed: 0 };
    for (const bucket of buckets) {
      total.requests += requests(bucket);
      for (const key of Object.keys(total)) {
        if (key !== 'requests') total[key] += bucket[key];
      }
    }
    const cacheMeasured = total.cacheHits + total.cacheMisses > 0;
    const rows = [
      ['Requests', number.format(total.requests)], ['HTTP errors', number.format(total.error)],
      ['Avg. request body (B)', avg(total.requestBodyBytes, total.requests)],
      ['Avg. response body (B)', avg(total.responseBodyBytes, total.requests)],
      ['Avg. duration (ms)', avg(total.durationUs / 1000, total.requests)],
      ['Cache hits / misses', cacheMeasured ? `${number.format(total.cacheHits)} / ${number.format(total.cacheMisses)}` : 'Unreported'],
      ['Reported cached rows served', cacheMeasured ? number.format(total.cachedRowsServed) : 'Unreported'],
    ];
    container.replaceChildren(...rows.map(([label, value]) => {
      const item = element('div');
      item.append(element('dt', label), element('dd', value));
      return item;
    }));
  }

  function addRows(table, buckets) {
    const head = table.createTHead().insertRow();
    for (const label of ['Bucket start', '2xx', 'Errors', 'Other', 'Error codes', 'Avg. in (B)', 'Avg. out (B)',
      'Avg. ms', 'Cache hits', 'Cache misses', 'Reported cached rows']) {
      const cell = element('th', label);
      cell.scope = 'col';
      head.append(cell);
    }
    const body = table.createTBody();
    for (const bucket of [...buckets].reverse()) {
      const count = requests(bucket);
      const row = body.insertRow();
      for (const value of [dateTime.format(bucket.startMs), bucket.ok, bucket.error, bucket.other, codes(bucket),
        avg(bucket.requestBodyBytes, count), avg(bucket.responseBodyBytes, count),
        avg(bucket.durationUs / 1000, count), bucket.cacheHits, bucket.cacheMisses, bucket.cachedRowsServed]) {
        row.insertCell().textContent = value;
      }
    }
  }

  function mount(section) {
    const controls = element('div', null, 'traffic-controls');
    const route = addSelect(controls, 'Route', [['', 'All service traffic']]);
    const range = addSelect(controls, 'Time range', [
      [15, '15 min'], [30, '30 min'], [60, '1 hour'], [120, '2 hours'], [240, '4 hours'],
      [480, '8 hours'], [720, '12 hours'], [1440, '24 hours'],
    ]);
    range.value = '480';
    const metric = addSelect(controls, 'Chart', Object.entries(metrics).map(([key, item]) => [key, item.title]));
    const older = element('button', 'Older');
    const newer = element('button', 'Newer');
    older.type = newer.type = 'button';
    controls.append(older, newer);
    const totals = element('dl', null, 'traffic-totals');
    const legend = element('div', null, 'traffic-legend');
    const canvas = document.createElement('canvas');
    canvas.setAttribute('role', 'img');
    const status = element('p', 'Loading traffic…', 'traffic-note');
    status.setAttribute('role', 'status');
    const point = element('p', 'Select a bar to inspect its bucket.', 'traffic-note');
    const details = document.createElement('details');
    const tableWrap = element('div', null, 'traffic-table');
    tableWrap.tabIndex = 0;
    tableWrap.setAttribute('role', 'region');
    tableWrap.setAttribute('aria-label', 'Scrollable traffic history');
    const table = document.createElement('table');
    tableWrap.append(table);
    details.append(element('summary', 'View five-minute buckets'), tableWrap);
    section.append(controls, totals, legend, canvas, status, point, details);

    let buckets = [];
    let offset = 0;
    let retention = 72 * 60;
    let selected = -1;
    let pending;
    const redraw = () => draw(canvas, buckets, selected, metrics[metric.value]);
    const showMetric = () => {
      const chart = metrics[metric.value];
      canvas.setAttribute('aria-label', `${chart.title} by five-minute bucket. Data table below.`);
      legend.replaceChildren(...chart.series.map(([title, color]) => {
        const item = element('span', title);
        item.style.setProperty('--series-color', color);
        return item;
      }));
      selected = -1;
      point.textContent = 'Select a bar to inspect its bucket.';
      redraw();
    };
    metric.addEventListener('change', showMetric);
    showMetric();
    const updateTable = () => {
      table.replaceChildren();
      if (details.open) addRows(table, buckets);
    };
    details.addEventListener('toggle', updateTable);
    if ('ResizeObserver' in window) new ResizeObserver(redraw).observe(canvas);
    canvas.addEventListener('click', (event) => {
      const width = canvas.clientWidth;
      const left = Math.min(58, width / 4);
      const x = event.clientX - canvas.getBoundingClientRect().left - left;
      if (x < 0 || x >= width - left - 12 || !buckets.length) return;
      selected = Math.floor(x / (width - left - 12) * buckets.length);
      const bucket = buckets[selected];
      const breakdown = metrics[metric.value].series.map(([label, , measure]) => `${label}: ${number.format(measure(bucket))}`);
      point.textContent = [dateTime.format(bucket.startMs), ...breakdown, `Errors ${codes(bucket)}`].join(' · ');
      redraw();
    });

    async function refresh() {
      pending?.abort();
      const controller = new AbortController();
      pending = controller;
      const query = new URLSearchParams({ minutes: range.value, offset: String(offset) });
      if (route.value) query.set('route', route.value);
      try {
        const service = encodeURIComponent(section.dataset.serviceTraffic);
        const data = await readJson(`/api/v1/${service}/traffic?${query}`, { signal: controller.signal });
        if (controller.signal.aborted) return;
        const previousRoute = route.value;
        route.replaceChildren(new Option('All service traffic', ''));
        for (const endpoint of data.routes) route.add(new Option(`${endpoint.method} ${endpoint.path}`, endpoint.id));
        if ([...route.options].some((option) => option.value === previousRoute)) route.value = previousRoute;
        buckets = data.buckets;
        retention = data.retentionHours * 60;
        const first = buckets[0].startMs;
        const last = Math.min(Date.now(), buckets.at(-1).startMs + bucketMs);
        status.textContent = `${dateTime.format(first)} – ${dateTime.format(last)} local time · Five-minute buckets${offset ? '' : ' · Latest bucket in progress'}`;
        if (!buckets.some(requests)) status.textContent += ' · No matching requests recorded';
        older.disabled = offset >= retention - Number(range.value);
        newer.disabled = offset === 0;
        selected = -1;
        point.textContent = 'Select a bar to inspect its bucket.';
        summarize(totals, buckets);
        updateTable();
        redraw();
      } catch (error) {
        if (!controller.signal.aborted) status.textContent = `Traffic unavailable (${error.message}).`;
      }
    }

    route.addEventListener('change', refresh);
    range.addEventListener('change', () => { offset = Math.min(offset, retention - Number(range.value)); refresh(); });
    older.addEventListener('click', () => { offset = Math.min(retention - Number(range.value), offset + Number(range.value)); refresh(); });
    newer.addEventListener('click', () => { offset = Math.max(0, offset - Number(range.value)); refresh(); });
    window.setInterval(() => { if (!document.hidden && offset === 0) refresh(); }, 60000);
    refresh();
  }

  document.querySelectorAll('[data-service-traffic]').forEach(mount);
})();
