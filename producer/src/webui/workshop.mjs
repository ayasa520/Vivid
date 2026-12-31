import {createWorkshopFilters, workshopTag, workshopTagStrings} from './workshop-filters.mjs';

export const workshopStrings = {
  en: {
    ...workshopTagStrings('en'),
    'workshop.title': 'Workshop',
    'workshop.placeholder': 'Search by keyword, Workshop link or ID',
    'workshop.search': 'Search Workshop',
    'workshop.filters': 'Filters',
    'workshop.reset': 'Reset',
    'workshop.done': 'View results',
    'workshop.all': 'All',
    'workshop.none': 'None',
    'workshop.only': 'Only',
    'workshop.onlyTag': 'Only {tag}',
    'workshop.selectAll': 'Select all in {group}',
    'workshop.clearGroup': 'Clear selections in {group}',
    'workshop.except': 'Except {tag}',
    'workshop.remove': 'Reset {filter}',
    'workshop.properties': 'Features',
    'workshop.features': 'More features',
    'workshop.types': 'Type',
    'workshop.ratings': 'Age rating',
    'workshop.resolutions': 'Resolution',
    'workshop.genres': 'Genre',
    'workshop.pick': 'Select at least one option in {group}.',
    'workshop.relevance': 'Best match',
    'workshop.rated': 'Top rated',
    'workshop.year': 'Popular · 1 year',
    'workshop.halfYear': 'Popular · 6 months',
    'workshop.quarter': 'Popular · 3 months',
    'workshop.month': 'Popular · 30 days',
    'workshop.trend': 'Popular · 7 days',
    'workshop.day': 'Popular · 1 day',
    'workshop.latest': 'Newest',
    'workshop.updated': 'Last updated',
    'workshop.popular': 'Most subscribed',
    'workshop.loading': 'Loading wallpapers…',
    'workshop.empty': 'No supported wallpapers found on this page.',
    'workshop.prev': 'Previous',
    'workshop.next': 'Next',
    'workshop.page': 'Page {page}',
    'workshop.pages': 'Workshop pages',
    'workshop.subscribe': 'Subscribe in Steam',
    'workshop.view': 'View in Steam',
    'workshop.browser': 'Open in browser',
    'workshop.configure': 'Library settings',
    'workshop.hint': 'Click Subscribe on the item page in Steam. Vivid will detect the wallpaper after Steam downloads it.',
    'workshop.noLibrary': 'After subscribing in Steam, add the Steam library containing Wallpaper Engine in Settings.',
    'workshop.error.failed': 'Unable to load the Workshop. Please try again.',
    'workshop.installed': 'Installed',
    'workshop.apply': 'Apply',
    'workshop.error.localOnly': 'Open Vivid on localhost to use the Workshop.',
    'workshop.error.invalid': 'Enter a keyword, a Steam Workshop item link or a valid item ID.',
    'workshop.error.network': 'Cannot reach Steam. Check your connection and try again.',
    'workshop.error.busy': 'Steam is limiting requests. Please try again later.',
    'workshop.error.invalidResponse': 'Steam returned an unreadable result. Please try again later.',
  },
  'zh-CN': {
    ...workshopTagStrings('zh-CN'),
    'workshop.title': '创意工坊',
    'workshop.placeholder': '搜索关键词、工坊链接或作品 ID',
    'workshop.search': '搜索创意工坊',
    'workshop.filters': '筛选条件',
    'workshop.reset': '重置筛选',
    'workshop.done': '查看结果',
    'workshop.all': '全部',
    'workshop.none': '无',
    'workshop.only': '仅此',
    'workshop.onlyTag': '只选“{tag}”',
    'workshop.selectAll': '全选“{group}”',
    'workshop.clearGroup': '清空“{group}”',
    'workshop.except': '排除{tag}',
    'workshop.remove': '重置“{filter}”',
    'workshop.properties': '特性',
    'workshop.features': '更多特性',
    'workshop.types': '类型',
    'workshop.ratings': '年龄分级',
    'workshop.resolutions': '分辨率',
    'workshop.genres': '题材',
    'workshop.pick': '请在“{group}”中至少选择一项。',
    'workshop.relevance': '最相关',
    'workshop.rated': '评分最高',
    'workshop.year': '最热门（近一年）',
    'workshop.halfYear': '最热门（近半年）',
    'workshop.quarter': '最热门（近三个月）',
    'workshop.month': '最热门（近一个月）',
    'workshop.trend': '最热门（近一周）',
    'workshop.day': '最热门（近一天）',
    'workshop.latest': '最新发布',
    'workshop.updated': '最近更新',
    'workshop.popular': '订阅最多',
    'workshop.loading': '正在加载壁纸…',
    'workshop.empty': '这一页没有找到支持的壁纸。',
    'workshop.prev': '上一页',
    'workshop.next': '下一页',
    'workshop.page': '第 {page} 页',
    'workshop.pages': '工坊翻页',
    'workshop.subscribe': '在 Steam 中订阅',
    'workshop.view': '在 Steam 中查看',
    'workshop.browser': '在浏览器中打开',
    'workshop.configure': '壁纸库设置',
    'workshop.hint': '请在 Steam 作品页点击“订阅”。下载完成后，Vivid 会自动识别这张壁纸。',
    'workshop.noLibrary': '在 Steam 中订阅后，请到设置中添加 Wallpaper Engine 所在的 Steam 库。',
    'workshop.error.failed': '无法加载创意工坊，请稍后重试。',
    'workshop.installed': '已安装',
    'workshop.apply': '应用',
    'workshop.error.localOnly': '请在本机打开 Vivid 使用创意工坊。',
    'workshop.error.invalid': '请输入关键词、Steam 创意工坊作品链接或有效的作品 ID。',
    'workshop.error.network': '暂时无法访问 Steam，请检查网络后重试。',
    'workshop.error.busy': 'Steam 正在限制请求频率，请稍后重试。',
    'workshop.error.invalidResponse': '无法读取 Steam 返回的结果，请稍后重试。',
  },
};

export function workshopLinks(id) {
  // Build both targets from the decimal file ID. An item can never supply
  // its own protocol command, host, or query parameters.
  if (typeof id !== 'string' || !/^[1-9][0-9]{0,19}$/.test(id) || BigInt(id) >= 18446744073709551615n)
    throw new TypeError('Invalid Workshop item ID');
  return {
    steam: `steam://url/CommunityFilePage/${id}`,
    web: `https://steamcommunity.com/sharedfiles/filedetails/?id=${id}`,
  };
}

export function workshopProject(projects, id) {
  // A copied project may retain the original workshopid in its manifest.
  // Only match the directory layout of an actual Steam installation.
  return projects.find(project =>
    /\/workshop\/content\/431960\/([1-9][0-9]*)\/?$/i.exec(project.path)?.[1] === id);
}

export function hasWorkshopLibrary(sources) {
  return sources.some(({type, path}) => type === 'steam' ||
    (type === 'folder' && /\/workshop\/content\/431960\/?$/i.test(path)));
}

function formatSize(size) {
  if (!size)
    return '';
  if (size < 1000)
    return `${size} B`;
  const unit = size >= 1e9 ? 'GB' : size >= 1e6 ? 'MB' : 'KB';
  const value = size / {GB: 1e9, MB: 1e6, KB: 1e3}[unit];
  return `${Number(value.toFixed(1))} ${unit}`;
}

function node(tag, className, text = '') {
  const element = document.createElement(tag);
  element.className = className;
  element.textContent = text;
  return element;
}

export function workshopPages(page, pages) {
  const start = Math.max(1, Math.min(page - 2, pages - 4));
  const numbers = [];
  if (start > 1)
    numbers.push(1);
  if (start > 2)
    numbers.push(null);
  for (let index = start; index <= Math.min(pages, start + 4); index++)
    numbers.push(index);
  if (start + 5 < pages)
    numbers.push(null);
  if (start + 4 < pages)
    numbers.push(pages);
  return numbers;
}

export function createWorkshop({t, requestJson, projects, sources, refreshProjects, selectProject,
                                updateInspector, syncSelect, openLibrary}) {
  const byId = name => document.getElementById(`workshop${name}`);
  const shell = document.querySelector('.app-shell');
  const column = document.querySelector('.project-column');
  const libraryTab = document.getElementById('libraryTab');
  const search = byId('Search');
  const sort = byId('Sort');
  const grid = byId('Grid');
  const dialog = byId('Detail');
  const api = (action, data = {}) => requestJson(`/api/workshop/${action}`, {
    method: 'POST', body: JSON.stringify(data),
  });
  const pending = new Map();
  let checking = false;
  let timer = 0;
  let active = false;
  let items = [];
  let selected = null;
  let notice = '';
  let error = '';
  let page = 1;
  let pages = 0;
  let filters;
  let filterTimer = 0;
  let emptyGroup = '';
  let explicitSort = false;
  let sequence = 0;
  let scrollTop = 0;
  let query = '';

  const tr = (key, replacements) => t(`workshop.${key}`, replacements);
  const local = id => workshopProject(projects(), id);

  function metadata(item, detail = false) {
    return [item.type && t(`type.${item.type}`), detail && workshopTag(item.resolution || '', t),
            formatSize(item.size)]
      .filter(Boolean).join(' · ') || `#${item.id}`;
  }

  function preview(item, large = false) {
    const image = document.createElement('img');
    image.alt = '';
    image.referrerPolicy = 'no-referrer';
    image.loading = large ? 'eager' : 'lazy';
    image.decoding = 'async';
    const size = large ? 768 : 384;
    const fallback = () => node('div', 'project-thumb-fallback', item.type ? t(`type.${item.type}`) : 'Steam');
    image.addEventListener('error', () => image.replaceWith(fallback()), {once: true});
    if (item.preview)
      image.src = `${item.preview}?imw=${size}&imh=${size}&ima=fit&impolicy=Letterbox&letterbox=false`;
    else
      return fallback();
    return image;
  }

  function renderGrid() {
    grid.replaceChildren(...items.map(item => {
      const card = node('article', 'project-card');
      const button = node('button', 'project-select-button');
      button.type = 'button';
      button.setAttribute('aria-haspopup', 'dialog');
      const thumb = node('div', 'project-thumb');
      const badge = node('span', 'workshop-badge');
      badge.dataset.id = item.id;
      thumb.append(preview(item), badge);
      if (item.approved) {
        const approved = node('span', 'workshop-approved', tr('tag.Approved'));
        thumb.append(approved);
      }
      const meta = node('div', 'project-meta');
      meta.append(node('div', 'project-title', item.title), node('div', 'project-subtitle', metadata(item)));
      button.append(thumb, meta);
      button.addEventListener('click', () => {
        selected = item;
        renderDetail(item);
        renderStatus();
        dialog.showModal();
      });
      card.append(button);
      return card;
    }));
    renderPager();
    renderStatus();
  }

  function renderPager() {
    byId('Pager').hidden = pages <= 1;
    byId('Prev').disabled = page <= 1;
    byId('Next').disabled = page >= pages;
    byId('Pages').replaceChildren(...workshopPages(page, pages).map(number => {
      if (!number)
        return node('span', '', '…');
      const button = node('button', 'secondary-button', number);
      button.type = 'button';
      button.setAttribute('aria-label', tr('page', {page: number}));
      if (number === page)
        button.setAttribute('aria-current', 'page');
      else
        button.addEventListener('click', () => load(number));
      return button;
    }));
  }

  function renderDetail(item) {
    byId('Title').textContent = item.title;
    byId('Description').textContent = item.description || '';
    byId('Preview').replaceChildren(preview(item, true));
    const links = workshopLinks(item.id);
    byId('Link').href = links.web;
    byId('Steam').href = links.steam;
  }

  function renderStatus() {
    const message = byId('Notice');
    const hasError = Boolean(error && !selected);
    message.classList.toggle('is-error', hasError);
    message.hidden = !hasError && !notice;
    message.textContent = hasError ? tr(`error.${error}`)
      : notice === 'pick' ? tr('pick', {group: tr(emptyGroup)}) : notice ? tr(notice) : '';
    for (const badge of grid.querySelectorAll('.workshop-badge')) {
      badge.hidden = !local(badge.dataset.id);
      badge.textContent = badge.hidden ? '' : tr('installed');
    }
    if (!selected)
      return;
    const installed = Boolean(local(selected.id));
    const needsLibrary = !installed && !hasWorkshopLibrary(sources());
    const steam = byId('Steam');
    steam.textContent = tr(installed ? 'view' : 'subscribe');
    steam.className = installed ? 'secondary-button' : 'primary-button';
    byId('Library').hidden = !needsLibrary;
    byId('Apply').hidden = !installed;
    byId('Meta').textContent = metadata(selected, true);
    const status = byId('Status');
    const statusKey = installed ? 'installed' : needsLibrary ? 'noLibrary'
      : pending.has(selected.id) ? '' : 'hint';
    status.hidden = !statusKey;
    status.textContent = statusKey ? tr(statusKey) : '';
  }

  // Let the browser dispatch the user's link immediately. It cannot tell us
  // whether Steam opened or whether the user actually clicked Subscribe.
  function watchItem() {
    if (!selected || local(selected.id))
      return;
    pending.delete(selected.id);
    pending.set(selected.id, Date.now());
    if (pending.size > 32)
      pending.delete(pending.keys().next().value);
    renderStatus();
    scheduleCheck(3000);
  }

  function scheduleCheck(delay) {
    clearTimeout(timer);
    if (pending.size && !document.hidden && hasWorkshopLibrary(sources()))
      timer = setTimeout(checkInstalls, delay);
  }

  function libraryChanged() {
    for (const id of pending.keys()) {
      if (local(id))
        pending.delete(id);
    }
    if (active)
      renderStatus();
    scheduleCheck(5000);
  }

  async function checkInstalls() {
    if (checking || document.hidden || !pending.size || !hasWorkshopLibrary(sources()))
      return;
    checking = true;
    try {
      const result = await api('installed', {ids: [...pending.keys()]});
      // Keep watching after closing the details dialog or switching back to
      // the library. Only a successful local lookup warrants a full scan.
      if (result.ids.some(id => pending.has(id) && !local(id)))
        await refreshProjects();
    } catch {
      // The producer or a removable drive may be briefly unavailable.
    } finally {
      checking = false;
      const now = Date.now();
      for (const [id, started] of pending) {
        if (now - started >= 30 * 60 * 1000)
          pending.delete(id);
      }
      if (active)
        renderStatus();
      const recent = [...pending.values()].some(started => now - started < 60000);
      scheduleCheck(recent ? 5000 : 20000);
    }
  }

  function scheduleSearch() {
    // Invalidate the old query immediately, then combine quick checkbox
    // changes into a single request to the public catalog.
    ++sequence;
    page = 1;
    clearTimeout(filterTimer);
    filterTimer = setTimeout(() => load(), 300);
  }

  async function load(nextPage = 1, refresh = false) {
    clearTimeout(filterTimer);
    const current = ++sequence;
    error = '';
    page = nextPage;
    pages = 0;
    items = [];
    grid.scrollTop = 0;
    if (window.scrollY > 0)
      window.scrollTo(0, 0);
    notice = 'loading';
    renderGrid();
    try {
      if (!filters) {
        const config = await api('filters');
        if (current !== sequence)
          return;
        filters = createWorkshopFilters(config, {t, node, byId, onChange: scheduleSearch});
        byId('FilterToggle').disabled = false;
      }
      const criteria = shell.classList.contains('is-workshop-item') ? {} : filters.query;
      emptyGroup = Object.keys(criteria).find(key => key !== 'features' && !criteria[key].length);
      if (emptyGroup) {
        notice = 'pick';
        renderStatus();
        return;
      }
      const result = await api('search', {text: query, filters: criteria, sort: sort.value, page, refresh});
      if (current !== sequence)
        return;
      items = result.items;
      pages = result.pages ?? 1;
      notice = items.length ? '' : 'empty';
      renderGrid();
    } catch (reason) {
      if (current !== sequence)
        return;
      notice = '';
      error = Object.hasOwn(workshopStrings.en, `workshop.error.${reason.message}`) ? reason.message : 'failed';
      renderStatus();
    }
  }

  function show(value) {
    if (active === value)
      return;
    if (value)
      scrollTop = column.scrollTop;
    active = value;
    shell.classList.toggle('is-workshop', active);
    libraryTab.setAttribute('aria-pressed', String(!active));
    byId('Tab').setAttribute('aria-pressed', String(active));
    updateInspector();
    if (active) {
      load(page);
    } else {
      ++sequence;
      clearTimeout(filterTimer);
      items = [];
      grid.replaceChildren();
      column.scrollTop = scrollTop;
    }
  }

  function updateQuery() {
    query = search.value.trim();
    // An exact file lookup is independent of the current browsing filters.
    // Keep them intact so clearing the search restores the same catalog.
    const direct = /^\d+$/.test(query) || query.includes('://');
    shell.classList.toggle('is-workshop-item', direct);
    sort.querySelector('[value="relevance"]').hidden = !query || direct;
    if (!explicitSort || sort.value === 'relevance')
      sort.value = query && !direct ? 'relevance' : 'trend';
    syncSelect(sort);
  }

  libraryTab.addEventListener('click', () => show(false));
  byId('Tab').addEventListener('click', () => show(true));
  search.addEventListener('input', () => {
    if (query && !search.value) {
      updateQuery();
      scheduleSearch();
    }
  });
  byId('SearchForm').addEventListener('submit', event => {
    event.preventDefault();
    updateQuery();
    load();
  });
  sort.addEventListener('change', () => {
    explicitSort = sort.value !== 'relevance';
    load();
  });
  byId('Steam').addEventListener('click', watchItem);
  byId('Link').addEventListener('click', watchItem);
  byId('Library').addEventListener('click', () => {
    dialog.close();
    openLibrary();
  });
  byId('Apply').addEventListener('click', () => {
    const project = selected && local(selected.id);
    if (project) {
      dialog.close();
      show(false);
      selectProject(project);
    }
  });
  byId('Close').addEventListener('click', () => dialog.close());
  dialog.addEventListener('close', () => {
    selected = null;
    byId('Preview').replaceChildren();
  });
  byId('Prev').addEventListener('click', () => load(page - 1));
  byId('Next').addEventListener('click', () => load(page + 1));
  document.addEventListener('visibilitychange', () => scheduleCheck(0));
  window.addEventListener('focus', () => scheduleCheck(0));
  return {
    get active() { return active; },
    libraryChanged,
    refresh: () => load(page, true),
    localize() {
      syncSelect(sort);
      filters?.localize();
      if (active)
        renderGrid();
    },
  };
}
