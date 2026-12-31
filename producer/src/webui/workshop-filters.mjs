const labels = {
  Approved: '精选', 'Audio responsive': '音频响应', Customizable: '可自定义',
  'Puppet Warp': '操控变形', 'Media Integration': '媒体集成', 'User Shortcut': '用户快捷方式',
  'Video Texture': '视频纹理',
  Abstract: '抽象', Animal: '动物', Anime: '动漫', Cartoon: '卡通', Cyberpunk: '赛博朋克',
  Fantasy: '奇幻', Game: '游戏', Girls: '女性', Guys: '男性', Landscape: '风景',
  Medieval: '中世纪', Memes: '迷因', Music: '音乐', Nature: '自然', 'Pixel art': '像素画',
  Relaxing: '放松', Retro: '复古', 'Sci-Fi': '科幻', Sports: '体育', Technology: '科技',
  Television: '影视', Vehicle: '交通工具', Unspecified: '未指定',
  Ultrawide: '超宽屏', Dual: '双屏', Triple: '三屏', Portrait: '竖屏',
  'Standard Definition': '标清', 'Dynamic resolution': '动态分辨率', 'Other resolution': '其他分辨率',
};

export function workshopTagStrings(locale) {
  return Object.fromEntries(Object.entries(labels).map(([tag, chinese]) =>
    [`workshop.tag.${tag}`, locale === 'zh-CN' ? chinese : tag]));
}

export function workshopTag(tag, t) {
  const localize = value => Object.hasOwn(labels, value) ? t(`workshop.tag.${value}`) : value;
  if (['Scene', 'Video', 'Web'].includes(tag))
    return t(`type.${tag.toLowerCase()}`);
  if (['Everyone', 'Questionable', 'Mature'].includes(tag))
    return t(`rating.${tag}`);
  const prefix = /^(Ultrawide|Dual|Triple|Portrait) (.+)$/.exec(tag);
  const label = prefix ? `${localize(prefix[1])} ${localize(prefix[2])}` : localize(tag);
  return label.replace(' x ', ' × ');
}

// Selections stay in catalog order, even when the user toggles values in a
// different order. This also makes the default selection easy to recognize.
export function changedFilters(groups, defaults, selection) {
  const changed = {};
  for (const [group, options] of Object.entries(groups)) {
    const values = options.filter(tag => selection[group].includes(tag));
    if (values.length !== defaults[group].length || values.some((tag, i) => defaults[group][i] !== tag))
      changed[group] = values;
  }
  return changed;
}

export function createWorkshopFilters({groups, defaults}, {t, node, byId, onChange}) {
  const tr = (key, args) => t(`workshop.${key}`, args);
  const label = tag => workshopTag(tag, t);
  const pane = byId('Pane');
  const panel = byId('Filters');
  const toggle = byId('FilterToggle');
  const sheet = byId('FilterSheet');
  const summary = byId('Summary');
  const reset = byId('Reset');
  const narrow = window.matchMedia('(max-width: 900px)');
  const controls = new Map();
  const counts = new Map();
  let expanded = true;
  let dirty = false;
  let selection = {...defaults};

  function layout() {
    if (narrow.matches) {
      sheet.prepend(panel);
      panel.hidden = false;
    } else {
      if (sheet.open)
        sheet.close();
      pane.prepend(panel);
      panel.hidden = !expanded;
    }
    toggle.setAttribute('aria-controls', narrow.matches ? sheet.id : panel.id);
    toggle.setAttribute('aria-expanded', String(narrow.matches ? sheet.open : expanded));
  }

  function change(group, values) {
    if (group)
      selection[group] = values;
    else
      selection = {...defaults};
    update();
    if (sheet.open)
      dirty = true;
    else
      onChange();
  }

  function action(text, handler, ariaLabel = text) {
    const button = node('button', 'secondary-button workshop-action', text);
    button.type = 'button';
    button.setAttribute('aria-label', ariaLabel);
    button.addEventListener('click', handler);
    return button;
  }

  function addOption(parent, group, tag) {
    const row = node('div', 'workshop-option');
    const option = node('label', '');
    const checkbox = document.createElement('input');
    checkbox.type = 'checkbox';
    checkbox.value = tag;
    checkbox.checked = selection[group].includes(tag);
    checkbox.addEventListener('change', () => {
      const selected = groups[group].filter(value => controls.get(value).checked);
      change(group, selected);
    });
    controls.set(tag, checkbox);
    option.append(checkbox, label(tag));
    row.append(option);
    if (group !== 'features') {
      row.append(action(tr('only'), () => change(group, [tag]), tr('onlyTag', {tag: label(tag)})));
    }
    parent.append(row);
  }

  function build() {
    const body = byId('Groups');
    const open = new Set([...body.querySelectorAll('details[open]')].map(el => el.dataset.group));
    if (!body.childElementCount)
      open.add('genres');
    body.replaceChildren();
    controls.clear();
    counts.clear();
    for (const [group, tags] of Object.entries(groups)) {
      const features = group === 'features';
      if (features) {
        for (const tag of tags.slice(0, 3))
          addOption(body, group, tag);
      }
      const section = node('details', 'workshop-group');
      section.dataset.group = group;
      section.open = open.has(group);
      const heading = node('summary', '', tr(group));
      const count = node('span', 'workshop-selection');
      heading.append(count);
      counts.set(group, count);
      section.append(heading);
      if (!features) {
        const tools = node('div', 'workshop-group-actions');
        tools.append(action(tr('all'), () => change(group, tags), tr('selectAll', {group: tr(group)})),
                     action(tr('none'), () => change(group, []), tr('clearGroup', {group: tr(group)})));
        section.append(tools);
      }
      for (const tag of features ? tags.slice(3) : tags)
        addOption(section, group, tag);
      body.append(section);
    }
    update();
  }

  function describe(group, values) {
    const options = groups[group];
    if (!values.length)
      return tr('none');
    if (values.length === options.length && group !== 'features')
      return tr('all');
    if (values.length <= 2)
      return values.map(label).join(' / ');
    if (group !== 'features' && values.length === options.length - 1)
      return tr('except', {tag: label(options.find(tag => !values.includes(tag)))});
    return `${values.length} / ${options.length}`;
  }

  function update() {
    const changed = changedFilters(groups, defaults, selection);
    reset.disabled = !Object.keys(changed).length;
    summary.replaceChildren();
    for (const [group, values] of Object.entries(selection)) {
      const tags = groups[group];
      for (const tag of tags)
        controls.get(tag).checked = values.includes(tag);
      const count = counts.get(group);
      if (group === 'features') {
        const extra = values.filter(value => tags.indexOf(value) >= 3);
        count.textContent = extra.length || '';
      } else {
        count.textContent = values.length === 1 ? label(values[0])
          : values.length === tags.length ? tr('all') : `${values.length} / ${tags.length}`;
      }
      count.classList.toggle('is-active', group in changed);
      if (group in changed) {
        const text = `${tr(group === 'features' ? 'properties' : group)} · ${describe(group, values)}`;
        const chip = action('', () => change(group, defaults[group]), tr('remove', {filter: text}));
        chip.title = text;
        chip.append(node('span', '', text), node('span', '', '×'));
        summary.append(chip);
      }
    }
  }

  toggle.addEventListener('click', () => {
    if (narrow.matches) {
      sheet.showModal();
      toggle.setAttribute('aria-expanded', 'true');
    } else {
      expanded = !expanded;
      layout();
    }
  });
  reset.addEventListener('click', () => change());
  byId('Done').addEventListener('click', () => sheet.close());
  sheet.addEventListener('close', () => {
    layout();
    if (dirty) {
      dirty = false;
      onChange();
    }
  });
  narrow.addEventListener('change', layout);
  layout();
  build();
  return {
    get query() { return changedFilters(groups, defaults, selection); },
    localize: build,
  };
}
