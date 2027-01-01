export function librarySnapshot(previous, {sources, unavailable}) {
  // A state snapshot arrives before the project scan and doesn't include
  // availability. Retain the scan result only while the indices still refer
  // to the same paths, and keep focused controls intact on routine refreshes.
  const sameSources = sources.length === previous.sources.length &&
    sources.every(({type, path}, i) => type === previous.sources[i].type && path === previous.sources[i].path);
  const sameAvailability = !unavailable || (unavailable.length === previous.unavailable.size &&
    unavailable.every(i => previous.unavailable.has(i)));
  if (sameSources && sameAvailability)
    return previous;
  return {sources, unavailable: new Set(unavailable)};
}

export function sourceLabel({type, path}, t) {
  const slash = path.lastIndexOf('/');
  if (type !== 'video' || slash < 0 || slash === path.length - 1)
    return {title: t(`library.${type}`), detail: path};

  return {
    title: path.slice(slash + 1),
    detail: t('library.videoFolder', {folder: path.slice(0, slash) || '/'}),
  };
}

export function createWallpaperLibrary(section, {t, requestJson, setStatus, setLocalizedStatus, refreshProjects}) {
  const add = section.querySelector('#libraryAdd');
  const addLabel = add.querySelector('span');
  const menu = section.querySelector('#libraryMenu');
  const choices = [...menu.querySelectorAll('button')];
  const icons = new Map([...menu.querySelectorAll('[data-source]')].map(button =>
    [button.dataset.source, button.querySelector('.icon')]));
  const list = section.querySelector('.library-paths');
  const row = section.querySelector('#librarySource').content.firstElementChild;
  const dialog = document.getElementById('libraryDialog');
  const form = dialog.querySelector('form');
  const {sourceType, path: input} = form.elements;
  const submit = form.querySelector('[type="submit"]');
  let snapshot = {sources: [], unavailable: new Set()};

  function render() {
    const index = [...list.querySelectorAll('button')].indexOf(document.activeElement);
    list.replaceChildren(...snapshot.sources.map((source, i) => {
      const {type, path} = source;
      const item = row.cloneNode(true);
      item.querySelector('.library-icon').append(icons.get(type).cloneNode(true));
      const label = item.querySelector('.library-label');
      const {title, detail} = sourceLabel(source, t);
      label.title = path;
      const name = label.querySelector('strong');
      name.textContent = title;
      label.querySelector('bdi').textContent = detail;
      if (snapshot.unavailable.has(i)) {
        const note = document.createElement('span');
        note.className = 'unavailable';
        note.textContent = t('library.unavailable');
        name.append(note);
      }
      const remove = item.querySelector('button');
      remove.title = t('library.remove', {path});
      remove.setAttribute('aria-label', remove.title);
      remove.addEventListener('click', () => update(type, 'remove', [path]));
      return item;
    }));
    // After a removal keep keyboard navigation on the next source, or
    // return to the add button when the last source disappears.
    if (index >= 0) {
      const next = list.children[index] ?? list.lastElementChild;
      (next?.querySelector('button') ?? add).focus({preventScroll: true});
    }
  }

  function sync(response) {
    const previous = snapshot;
    snapshot = librarySnapshot(previous, response);
    if (snapshot === previous)
      return;
    render();
    if (previous.sources.length && snapshot.sources.length > previous.sources.length)
      list.scrollTop = list.scrollHeight;
  }

  function feedback(target, key = '', error = false) {
    const message = target.querySelector('.library-feedback');
    message.dataset.error = String(error);
    message.dataset.i18n = key;
    message.textContent = key ? t(key) : '';
    if (target === dialog)
      input.setAttribute('aria-invalid', String(error));
  }

  async function update(type, operation, paths) {
    if (section.disabled)
      return;
    const manual = operation === 'add' && paths !== undefined;
    const target = manual ? dialog : section;
    const focused = document.activeElement;
    section.disabled = true;
    if (manual) {
      form.inert = true;
      submit.textContent = t('status.saving');
    }
    feedback(target);
    try {
      if (!paths) {
        addLabel.textContent = t('sceneAssets.choosing');
        const selection = await requestJson('/api/wallpaper/choose-sources', {
          method: 'POST',
          body: JSON.stringify({type, locale: document.documentElement.lang}),
        });
        paths = selection.paths;
        if (!paths.length)
          return;
      }
      setLocalizedStatus('status.saving', 'working');
      const result = await requestJson('/api/wallpaper/sources', {
        method: 'POST',
        body: JSON.stringify({type, operation, paths}),
      });
      if (result.unchanged && operation === 'add') {
        feedback(target, 'library.duplicate');
      } else if (manual) {
        dialog.close();
      }
    } catch (error) {
      if (!paths) {
        setStatus(t('library.chooseError', {error: error.message}), 'error');
        return;
      }
      if (error.status === 400 || error.status === 413) {
        feedback(target, error.status === 413 ? 'library.tooLarge' : `library.invalid.${type}`, true);
        setLocalizedStatus('status.connected', 'ok');
        return;
      }
      setStatus(error.message, 'error', error.target);
    } finally {
      addLabel.textContent = t('library.addSource');
      section.disabled = false;
      if (manual) {
        form.inert = false;
        submit.textContent = t('library.add');
      }
      if (dialog.open)
        input.focus();
      else if (document.activeElement === document.body && section.offsetParent)
        (section.contains(focused) ? focused : add).focus({preventScroll: true});
    }
    // The producer may have saved the list even if a scene failed to restart.
    await refreshProjects({syncSources: true});
  }

  function closeMenu() {
    menu.hidden = true;
    add.setAttribute('aria-expanded', 'false');
  }

  function openMenu(initial = choices[0]) {
    if (section.disabled)
      return;
    feedback(section);
    menu.hidden = false;
    add.setAttribute('aria-expanded', 'true');
    initial.focus({preventScroll: true});
  }

  add.addEventListener('click', () => menu.hidden ? openMenu() : closeMenu());
  for (const button of choices) {
    button.addEventListener('click', () => {
      closeMenu();
      add.focus({preventScroll: true});
      if (button.dataset.source) {
        update(button.dataset.source, 'add');
      } else {
        form.reset();
        feedback(dialog);
        submit.disabled = true;
        dialog.showModal();
      }
    });
  }

  const actions = add.parentElement;
  actions.addEventListener('keydown', event => {
    if (event.key === 'Escape' && !menu.hidden) {
      closeMenu();
      add.focus();
      return;
    }
    const up = event.key === 'ArrowUp';
    if (event.target === add) {
      if (up || event.key === 'ArrowDown') {
        event.preventDefault();
        openMenu(up ? choices.at(-1) : choices[0]);
      }
      return;
    }
    const index = choices.indexOf(event.target);
    const next = {
      ArrowDown: (index + 1) % choices.length,
      ArrowUp: (index + choices.length - 1) % choices.length,
      Home: 0,
      End: choices.length - 1,
    }[event.key];
    if (next !== undefined) {
      event.preventDefault();
      choices[next].focus();
    }
  });

  function dismissMenu(event) {
    if (!menu.hidden && !actions.contains(event.target))
      closeMenu();
  }
  document.addEventListener('pointerdown', dismissMenu);
  document.addEventListener('focusin', dismissMenu);

  form.addEventListener('input', () => {
    feedback(dialog);
    submit.disabled = !input.value.trim();
  });
  form.addEventListener('submit', event => {
    event.preventDefault();
    update(sourceType.value, 'add', [input.value]);
  });
  for (const button of form.querySelectorAll('[type="button"]'))
    button.addEventListener('click', () => dialog.close());
  dialog.addEventListener('cancel', event => {
    if (section.disabled)
      event.preventDefault();
  });

  return {
    sync, render, openMenu,
    get sources() { return snapshot.sources; },
  };
}
