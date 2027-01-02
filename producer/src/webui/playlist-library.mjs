import {confirmAction, setSelectValue} from './vivid-controls.mjs';

export function uniqueTags(tags) {
  const values = new Map();
  for (const value of tags) {
    const tag = value.trim();
    if (tag && !values.has(tag.toLowerCase()))
      values.set(tag.toLowerCase(), tag);
  }
  return [...values.values()];
}

export function applyProjectMetadata(project, metadata) {
  const entry = metadata?.[project.configId] ?? {};
  project.favorite = Boolean(entry.favorite);
  project.authorTags ??= project.tags ?? [];
  project.customTags = entry.tags ?? [];
  project.tags = uniqueTags([...project.authorTags, ...project.customTags]);
}

// Resolve against installed wallpapers only. An explicit choice remains in
// the list when its tags change. A hidden rating always wins over membership.
export function matchingProjects(projects, rule, ratings = {Mature: false}) {
  const available = new Map();
  for (const project of projects) {
    if (ratings[project.contentrating] !== false && !available.has(project.configId))
      available.set(project.configId, project);
  }
  const result = new Set((rule.items ?? []).map(id => available.get(id)).filter(Boolean));
  if (rule['auto-fill'] !== false) {
    const excluded = new Set(rule.excluded);
    const tags = uniqueTags(rule.tags ?? []).map(tag => tag.toLowerCase());
    const matches = [...available.values()].filter(project => {
      if (excluded.has(project.configId) || (rule['favorites-only'] && !project.favorite))
        return false;
      if (!tags.length)
        return true;
      const values = (project.tags?.length ? project.tags : ['Unspecified']).map(tag => tag.toLowerCase());
      const includes = tag => values.includes(tag);
      return rule['match-all-tags'] ? tags.every(includes) : tags.some(includes);
    });
    matches.sort((a, b) => {
      const left = a.title.toLowerCase();
      const right = b.title.toLowerCase();
      return left < right ? -1 : left > right ? 1 : 0;
    });
    for (const project of matches)
      result.add(project);
  }
  return [...result];
}

export function changeMembership(rule, id, remove, before = null) {
  if (!remove && before === id)
    return rule;
  const items = (rule.items ?? []).filter(item => item !== id);
  const excluded = new Set(rule.excluded);
  if (remove) {
    if (rule['auto-fill'] !== false)
      excluded.add(id);
  } else {
    excluded.delete(id);
    const index = items.indexOf(before);
    items.splice(index < 0 ? items.length : index, 0, id);
  }
  return {...rule, items, excluded: [...excluded]};
}

const ADD = 'M5 12h14M12 5v14';
const CHECK = 'm5 12 4 4L19 6';
const REMOVE = 'M5 12h14';
const CLOSE = 'M6 6l12 12M6 18 18 6';
const HEART = 'M20.8 4.6a5.5 5.5 0 0 0-7.8 0l-1 1-1-1a5.5 5.5 0 0 0-7.8 7.8L12 21l8.8-8.6a5.5 5.5 0 0 0 0-7.8Z';

export function node(tag, className = '', text = '') {
  const element = document.createElement(tag);
  element.className = className;
  element.textContent = text;
  return element;
}

export function labelButton(button, label) {
  button.title = label;
  button.setAttribute('aria-label', label);
}

export function iconButton(path, label, className = 'icon-button secondary-button') {
  const button = node('button', className);
  button.type = 'button';
  labelButton(button, label);
  button.innerHTML = `<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="${path}"/></svg>`;
  return button;
}

export function projectActions(project, t) {
  const heart = iconButton(HEART,
    t(project.favorite ? 'playlist.unfavorite' : 'playlist.favorite', {title: project.title}),
    'project-action project-favorite');
  heart.setAttribute('aria-pressed', String(project.favorite));
  const queue = iconButton(ADD, t('playlist.addItem'), 'icon-button project-queue');
  queue.setAttribute('aria-pressed', 'false');
  const more = iconButton('M5 12h.01M12 12h.01M19 12h.01', t('playlist.more', {title: project.title}),
    'project-action project-more');
  more.setAttribute('aria-haspopup', 'menu');
  return [heart, queue, more];
}

function createProjectMenu({tr, t, contains, toggle, editTags, toggleFavorite, settings, report}) {
  const menu = document.getElementById('projectMenu');
  let anchor;

  function close(restore = false) {
    if (menu.hidden)
      return;
    menu.hidden = true;
    menu.replaceChildren();
    if (restore)
      anchor?.focus({preventScroll: true});
    anchor = null;
  }

  function item(path, text, run) {
    const button = iconButton(path, text, 'secondary-button');
    button.setAttribute('role', 'menuitem');
    button.append(node('span', '', text));
    button.tabIndex = -1;
    button.addEventListener('click', () => {
      close(true);
      run();
    });
    menu.append(button);
  }

  function open(event, project, button) {
    event.preventDefault();
    close();
    anchor = button;
    const queued = contains(project);
    item(queued ? REMOVE : ADD, tr(queued ? 'removeItem' : 'addItem'), () => toggle(project));
    item(HEART, tr(project.favorite ? 'removeFavorite' : 'addFavorite'), () => toggleFavorite(project));
    item('M3 3h9l9 9-9 9-9-9ZM8 8h.01', tr('editTags'), () => editTags(project));
    menu.append(node('hr'));
    item('M4 7h8m5 0h3M4 17h3m5 0h8M12 5h5v4h-5ZM7 15h5v4H7Z',
      t('action.openWallpaperSettings'), () => settings(project));
    item('M4 4h16v13H9l-5 4ZM12 8v2m0 3h.01', t('report.action'), () => report(project));
    menu.setAttribute('aria-label', project.title);
    menu.hidden = false;
    const box = button.getBoundingClientRect();
    const usePoint = event.type === 'contextmenu' && (event.clientX || event.clientY);
    const x = usePoint ? event.clientX : box.left;
    const y = usePoint ? event.clientY : Math.min(box.bottom, box.top + 36);
    menu.style.left = Math.max(8, Math.min(x, innerWidth - menu.offsetWidth - 8)) + 'px';
    menu.style.top = Math.max(8, Math.min(y, innerHeight - menu.offsetHeight - 8)) + 'px';
    menu.firstElementChild.focus({preventScroll: true});
  }

  menu.addEventListener('contextmenu', event => event.preventDefault());
  menu.addEventListener('keydown', event => {
    if (event.key === 'Escape' || event.key === 'Tab') {
      close(true);
      if (event.key === 'Escape')
        event.preventDefault();
      return;
    }
    const items = [...menu.querySelectorAll('button')];
    const current = items.indexOf(document.activeElement);
    const key = {ArrowDown: current + 1, ArrowUp: current - 1, Home: 0, End: items.length - 1}[event.key];
    if (Number.isInteger(key)) {
      event.preventDefault();
      items[(key + items.length) % items.length].focus({preventScroll: true});
    }
  });
  for (const type of ['pointerdown', 'focusin', 'scroll']) {
    document.addEventListener(type, event => {
      if (!menu.hidden && !menu.contains(event.target))
        close();
    }, true);
  }
  window.addEventListener('resize', () => close());
  window.addEventListener('blur', () => close());
  return open;
}

export function createPlaylistLibrary({
  tr, t, config, rules, save, edit, manage, matches, cards, currentPath,
  preview, select, editTags, toggleFavorite, settings, report, refreshStatus,
}) {
  const bar = document.getElementById('playlistBar');
  const picker = document.getElementById('playlistPicker');
  const count = document.getElementById('playlistCount');
  const strip = document.getElementById('playlistStrip');
  const expand = document.getElementById('playlistExpand');
  const notice = document.getElementById('playlistNotice');
  const play = document.getElementById('playlistPlay');
  const clear = document.getElementById('playlistClear');
  const configure = document.getElementById('playlistConfigure');
  const create = document.getElementById('playlistCreate');
  let selected = 0;
  let followPlayback = true;
  let currentDisplay;
  let queue = [];
  let members = new Set();
  let drag;
  let picked = false;
  let promote = false;
  const collapseKey = 'vivid-webui-playlist-collapsed';
  let collapsed = window.localStorage.getItem(collapseKey) === 'true';
  const current = () => rules()[selected] ?? {name: tr('queue'), 'auto-fill': false};
  const contains = project => members.has(project.configId);

  function syncCard(card, project) {
    const button = card.querySelector('.project-queue');
    const queued = contains(project);
    if (button.getAttribute('aria-pressed') !== String(queued)) {
      button.setAttribute('aria-pressed', String(queued));
      button.querySelector('path').setAttribute('d', queued ? CHECK : ADD);
    }
    labelButton(button, tr(queued ? 'removeItem' : 'addItem'));
  }

  async function change(project, remove, before = null) {
    followPlayback = false;
    const saved = await save(previous => {
      const updated = [...previous];
      remove ??= contains(project);
      updated[selected] = changeMembership(current(), project.configId, remove, before);
      return updated;
    });
    if (saved && !remove && !strip.hidden) {
      const index = queue.findIndex(item => item.configId === project.configId);
      strip.children[index]?.scrollIntoView({inline: 'nearest', block: 'nearest'});
    }
  }

  const toggle = project => change(project);
  const openMenu = createProjectMenu({tr, t, contains, toggle, editTags, toggleFavorite, settings, report});

  function menu(event, project, button) {
    // Keep the menu's add/remove action tied to the list the user saw,
    // even if the desktop schedule changes while the menu is open.
    followPlayback = false;
    openMenu(event, project, button);
  }

  function dragCard(event, project) {
    if (contains(project)) {
      event.preventDefault();
      return;
    }
    followPlayback = false;
    drag = project;
    event.dataTransfer.effectAllowed = 'copy';
    event.dataTransfer.setData('text/plain', project.title);
    bar.classList.add('is-drop');
  }

  function endDrag() {
    drag = null;
    bar.classList.remove('is-drop');
    strip.querySelector('.is-drop')?.classList.remove('is-drop');
  }

  bar.addEventListener('dragover', event => {
    if (drag) {
      event.preventDefault();
      event.dataTransfer.dropEffect = contains(drag) ? 'move' : 'copy';
    }
  });
  bar.addEventListener('drop', event => {
    if (drag) {
      event.preventDefault();
      change(drag, false);
      endDrag();
    }
  });
  document.addEventListener('dragend', endDrag);

  function thumbnail(project, index) {
    const item = node('li');
    const button = node('button', 'secondary-button');
    button.type = 'button';
    button.draggable = true;
    labelButton(button, project.title);
    if (project.previewPath) {
      const image = node('img');
      image.loading = 'lazy';
      image.src = preview(project);
      image.alt = '';
      image.draggable = false;
      button.append(image);
    } else {
      button.textContent = project.title.slice(0, 1);
    }
    button.addEventListener('click', () => select(project));
    button.addEventListener('contextmenu', event => menu(event, project, button));
    button.addEventListener('dragstart', event => {
      followPlayback = false;
      drag = project;
      event.dataTransfer.effectAllowed = 'move';
      event.dataTransfer.setData('text/plain', project.title);
    });
    item.addEventListener('dragover', event => {
      if (!drag || drag === project)
        return;
      event.preventDefault();
      item.classList.add('is-drop');
    });
    item.addEventListener('dragleave', () => item.classList.remove('is-drop'));
    item.addEventListener('drop', event => {
      if (!drag)
        return;
      event.preventDefault();
      event.stopPropagation();
      const moving = drag;
      endDrag();
      if (moving === project)
        return;
      const after = event.clientX >= item.getBoundingClientRect().left + item.offsetWidth / 2;
      const before = queue[index + Number(after)]?.configId;
      if (before !== moving.configId)
        change(moving, false, before);
    });
    const remove = iconButton(CLOSE, tr('removeTitle', {title: project.title}), 'icon-button');
    remove.addEventListener('click', () => change(project, true));
    item.append(button, remove);
    return item;
  }

  function displayStrip() {
    // An empty list hides the strip temporarily. Only the user's toggle
    // changes how nonempty lists open, including after a scheduled switch.
    strip.hidden = collapsed || !queue.length;
    expand.disabled = !queue.length;
    expand.setAttribute('aria-expanded', String(!strip.hidden));
    labelButton(expand, tr(strip.hidden ? 'expand' : 'collapse'));
  }

  function render(index, follow = index === undefined ? followPlayback : false) {
    const all = rules();
    followPlayback = follow;
    if (index !== undefined)
      picked = !follow;
    selected = Math.min(Math.max(0, all.length - 1), Math.max(0, index ?? selected));
    const options = (all.length ? all : [current()]).map((rule, i) => new Option(rule.name, String(i)));
    picker.replaceChildren(...options, new Option(tr('manage'), 'manage'));
    setSelectValue(picker, selected);
    queue = all.length ? matches(selected) : [];
    members = new Set(queue.map(project => project.configId));
    count.textContent = String(queue.length);
    const scroll = strip.scrollLeft;
    strip.replaceChildren(...queue.map(thumbnail));
    strip.scrollLeft = scroll;
    clear.disabled = !queue.length && !current().items?.length;
    displayStrip();
    for (const card of cards().values())
      syncCard(card, {configId: card.dataset.configId});
  }

  function updateStatus(active, message, display) {
    if (display !== currentDisplay) {
      followPlayback = true;
      picked = false;
      currentDisplay = display;
    }
    if (followPlayback && active && active.index !== selected && rules()[active.index])
      render(active.index, true);
    const enabled = Boolean(config()['change-wallpaper']);
    if (active?.index === selected)
      picked = false;
    promote = picked && selected > 0 && queue.length > 0 &&
      (!enabled || (active && active.index !== selected));
    const noticeText = enabled && (!active || active.index !== selected || !rules().length)
      ? message : !queue.length ? tr('hint') : '';
    if (notice.textContent !== noticeText)
      notice.textContent = noticeText;
    notice.title = message;
    play.disabled = !enabled && !queue.length && !rules().length;
    const playing = enabled && !promote;
    play.setAttribute('aria-pressed', String(playing));
    play.querySelector('path').setAttribute('d', playing ? 'M6 5h4v14H6ZM14 5h4v14h-4Z' : 'M6 4v16l13-8Z');
    play.querySelector('span').textContent = tr(promote ? 'prefer' : playing ? 'pause' : 'play');
    labelButton(play, tr(promote ? 'priority' : playing ? 'stopAuto' : 'startAuto'));
    const path = currentPath();
    const index = queue.findIndex(project => project.path === path);
    const previous = strip.querySelector('[aria-current]');
    if (previous !== strip.children[index]) {
      previous?.removeAttribute('aria-current');
      strip.children[index]?.setAttribute('aria-current', 'true');
    }
  }

  picker.addEventListener('change', () => {
    if (picker.value === 'manage') {
      setSelectValue(picker, selected);
      manage(selected);
    } else {
      render(Number(picker.value));
      strip.scrollLeft = 0;
      refreshStatus();
    }
  });
  create.addEventListener('click', () => edit(-1, false));
  configure.addEventListener('click', () => edit(rules().length ? selected : -1, false));
  play.addEventListener('click', () => {
    const enabled = config()['change-wallpaper'];
    const updated = [...rules()];
    if (promote) {
      updated.splice(selected, 1);
      updated.unshift({...current(), enabled: true});
      save(updated, rules(), {'change-wallpaper': true}, 0);
      return;
    }
    if (!enabled && updated[selected]?.enabled === false)
      updated[selected] = {...updated[selected], enabled: true};
    save(updated, rules(), {'change-wallpaper': !enabled});
  });
  clear.addEventListener('click', async () => {
    // A scheduled switch may change the highlighted list while the dialog is open.
    const previous = rules();
    const index = selected;
    const rule = current();
    const message = tr(rule['auto-fill'] === false ? 'clearConfirm' : 'clearSmart', rule);
    if (!await confirmAction(tr('clear'), message))
      return;
    const updated = [...previous];
    updated[index] = {...rule, items: [], excluded: [], 'auto-fill': false};
    save(updated, previous);
  });
  expand.addEventListener('click', () => {
    collapsed = !collapsed;
    displayStrip();
    window.localStorage.setItem(collapseKey, String(collapsed));
  });
  window.addEventListener('storage', event => {
    if (event.key === collapseKey || event.key === null) {
      collapsed = event.newValue === 'true';
      displayStrip();
    }
  });
  strip.addEventListener('wheel', event => {
    if (event.deltaX || !event.deltaY || strip.scrollWidth <= strip.clientWidth)
      return;
    strip.scrollLeft += event.deltaY;
    event.preventDefault();
  }, {passive: false});
  return {
    render, updateStatus, menu, syncCard, toggle, dragCard,
    busy(value) {
      for (const control of [picker.closest('.playlist-picker'), configure, create, play, clear])
        control.inert = value;
    },
  };
}
