export function confirmAction(action, message) {
  const dialog = document.getElementById('confirmDialog');
  if (dialog.open)
    return Promise.resolve(false);
  dialog.querySelector('h2').textContent = action;
  dialog.querySelector('p').textContent = message;
  dialog.querySelector('.danger-button').textContent = action;
  // Escape and backdrop dismissal preserve a dialog's previous returnValue.
  dialog.returnValue = 'cancel';
  return new Promise(resolve => {
    dialog.addEventListener('close', () => resolve(dialog.returnValue === 'confirm'), {once: true});
    dialog.showModal();
  });
}

// Measure against the visible viewport, not the scrolling panel containing
// the control. Keep the preferred side when it fits and otherwise choose the
// side with more space. Only the menu scrolls when neither side is tall enough.
export function popupPlacement(anchor, size, viewport, {above = false, end = false} = {}) {
  const gap = 6;
  const margin = 8;
  const left = viewport.left + margin;
  const right = viewport.left + viewport.width - margin;
  const top = viewport.top + margin;
  const bottom = viewport.top + viewport.height - margin;
  const up = Math.max(0, anchor.top - gap - top);
  const down = Math.max(0, bottom - anchor.bottom - gap);
  if (size.height > (above ? up : down))
    above = up > down;
  const height = Math.min(size.height, above ? up : down);
  const width = Math.min(size.width, right - left);
  const x = end ? anchor.right - width : anchor.left;
  return {
    left: Math.max(left, Math.min(x, right - width)),
    top: above ? anchor.top - gap - height : anchor.bottom + gap,
    height,
    above,
  };
}

function showPopup(anchor, panel, options, close) {
  // A top-layer panel escapes overflow, transforms and containment while
  // remaining a child of the owning dialog for focus and event handling.
  const parent = panel.parentElement;
  const topLayer = typeof panel.showPopover === 'function';
  if (topLayer)
    panel.popover = 'manual';
  else
    (anchor.closest('dialog') ?? document.body).append(panel);
  panel.hidden = false;
  if (topLayer)
    panel.showPopover();

  const controller = new AbortController();
  const {signal} = controller;
  const visual = window.visualViewport;
  function place() {
    const box = anchor.getBoundingClientRect();
    if (!box.width || !box.height) {
      close();
      return;
    }
    const viewport = {
      left: visual?.offsetLeft ?? 0,
      top: visual?.offsetTop ?? 0,
      width: visual?.width ?? document.documentElement.clientWidth,
      height: visual?.height ?? document.documentElement.clientHeight,
    };
    const previousScroll = panel.scrollTop;
    panel.style.setProperty('--anchor-width', box.width + 'px');
    panel.style.setProperty('--popup-width', Math.max(0, viewport.width - 16) + 'px');
    panel.style.maxHeight = '';
    const position = popupPlacement(box, {width: panel.offsetWidth, height: panel.offsetHeight}, viewport, options);
    panel.style.maxHeight = position.height + 'px';
    panel.style.left = position.left + 'px';
    panel.style.top = position.top + 'px';
    panel.classList.toggle('opens-above', position.above);
    panel.scrollTop = previousScroll;
  }

  let frame;
  function reposition(event) {
    if (signal.aborted || (event?.type === 'scroll' && event.target === panel) || frame)
      return;
    frame = requestAnimationFrame(() => {
      frame = null;
      place();
    });
  }

  place();
  const resize = new ResizeObserver(reposition);
  resize.observe(anchor);
  resize.observe(panel);
  const visibility = new IntersectionObserver(([entry]) => {
    if (!entry.isIntersecting && !signal.aborted)
      close();
  });
  visibility.observe(anchor);
  window.addEventListener('resize', reposition, {signal});
  window.addEventListener('scroll', reposition, {capture: true, signal});
  visual?.addEventListener('resize', reposition, {signal});
  visual?.addEventListener('scroll', reposition, {signal});
  window.addEventListener('blur', close, {signal});
  panel.addEventListener('toggle', reposition, {capture: true, signal});
  const dismissOutside = event => {
    if (!anchor.contains(event.target) && !panel.contains(event.target))
      close();
  };
  document.addEventListener('pointerdown', dismissOutside, {capture: true, signal});
  document.addEventListener('focusin', dismissOutside, {signal});
  document.addEventListener('keydown', event => {
    if (event.key !== 'Escape')
      return;
    // Never dismiss the containing modal with the same key as its list.
    event.preventDefault();
    event.stopPropagation();
    close();
    anchor.focus({preventScroll: true});
  }, {capture: true, signal});

  return () => {
    controller.abort();
    cancelAnimationFrame(frame);
    resize.disconnect();
    visibility.disconnect();
    if (topLayer && panel.matches(':popover-open'))
      panel.hidePopover();
    panel.hidden = true;
    if (!topLayer)
      parent.append(panel);
  };
}

export function createPopup(anchor, panel, options = {}) {
  let dismiss;
  panel.hidden = true;
  anchor.setAttribute('aria-expanded', 'false');
  function close() {
    if (!dismiss) return;
    dismiss();
    dismiss = null;
    anchor.setAttribute('aria-expanded', 'false');
    options.onClose?.();
  }
  function open() {
    if (dismiss || !anchor.getClientRects().length) return;
    anchor.setAttribute('aria-expanded', 'true');
    dismiss = showPopup(anchor, panel, options, close);
  }
  return {open, close, toggle() { dismiss ? close() : open(); }};
}

const selectViews = new WeakMap();
let nextSelectId = 0;

export function syncSelect(select) {
  selectViews.get(select)?.();
}

export function setSelectValue(select, value) {
  select.value = value ?? '';
  syncSelect(select);
}

export function enhanceSelect(nativeSelect) {
  if (selectViews.has(nativeSelect)) return;

  const wrapper = document.createElement('div');
  wrapper.className = 'custom-select';

  // Toolbar buttons can supply their own icon and count. The entire button
  // is the anchor and keyboard target, with the same list as a form field.
  const button = nativeSelect.parentElement.querySelector(':scope > button.custom-select-trigger');
  const trigger = button ?? document.createElement('div');
  if (!button) {
    trigger.className = 'custom-select-trigger';
    trigger.setAttribute('role', 'combobox');
  }

  const text = trigger.querySelector('.custom-select-trigger-text') ?? document.createElement('span');
  if (!text.parentElement) {
    text.className = 'custom-select-trigger-text';
    trigger.append(text);
  }

  const arrow = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  arrow.setAttribute('class', 'custom-select-arrow');
  arrow.setAttribute('viewBox', '0 0 24 24');
  arrow.setAttribute('fill', 'none');
  arrow.setAttribute('stroke', 'currentColor');
  arrow.setAttribute('stroke-width', '2.5');
  arrow.setAttribute('stroke-linecap', 'round');
  arrow.setAttribute('stroke-linejoin', 'round');
  arrow.innerHTML = '<path d="m6 9 6 6 6-6"/>';

  trigger.append(arrow);

  const dropdown = document.createElement('div');
  dropdown.className = 'custom-select-dropdown';
  dropdown.id = `select-menu-${++nextSelectId}`;
  dropdown.setAttribute('role', 'listbox');
  dropdown.setAttribute('aria-hidden', 'true');
  trigger.setAttribute('aria-controls', dropdown.id);

  wrapper.append(trigger, dropdown);
  nativeSelect.parentNode.insertBefore(wrapper, nativeSelect);
  wrapper.append(nativeSelect);

  // A wrapping label forwards clicks to the select. Keep it unfocusable so
  // releasing the mouse doesn't blur the trigger and close the menu.
  nativeSelect.hidden = true;

  const popup = createPopup(trigger, dropdown, {
    above: nativeSelect.dataset.placement === 'above',
    onClose() {
      wrapper.classList.remove('is-open');
      trigger.removeAttribute('aria-activedescendant');
      dropdown.setAttribute('aria-hidden', 'true');
    },
  });
  let activeIndex = -1;
  let choices = [];

  function syncText() {
    text.textContent = nativeSelect.selectedOptions[0]?.textContent ?? '';
    trigger.title = text.textContent;
    const label = nativeSelect.getAttribute('aria-label') || wrapper.closest('.property-row, .setting-row, label')
      ?.querySelector('.property-name, .setting-name, .visually-hidden, :scope > span[data-i18n]')?.textContent;
    if (label) {
      trigger.setAttribute('aria-label', button ? label + ' · ' + text.textContent : label);
      dropdown.setAttribute('aria-label', label);
    }
    trigger.setAttribute('aria-disabled', String(nativeSelect.disabled));
    trigger.tabIndex = nativeSelect.disabled ? -1 : 0;
  }

  function choose(option) {
    // A change listener can rebuild the entire form or navigate to settings.
    // Detach the panel before letting that listener replace its anchor.
    popup.close();
    if (option && !nativeSelect.disabled) {
      nativeSelect.value = option.value;
      nativeSelect.dispatchEvent(new Event('change', {bubbles: true}));
    }
  }

  function renderOptions() {
    dropdown.replaceChildren();
    // Filter only the menu. A saved value remains selected while a dependent
    // property hides its option, and becomes available again when restored.
    choices = Array.from(nativeSelect.options).filter(option => !option.hidden && !option.disabled);
    activeIndex = choices.indexOf(nativeSelect.selectedOptions[0]);
    for (const option of choices) {
      const item = document.createElement('div');
      item.className = 'custom-select-option';
      item.id = `${dropdown.id}-${dropdown.childElementCount}`;
      item.setAttribute('role', 'option');
      item.setAttribute('aria-selected', String(option.selected));
      item.textContent = option.textContent;
      if (option.selected) item.classList.add('is-selected');
      item.addEventListener('click', evt => {
        evt.preventDefault();
        choose(option);
      });
      dropdown.append(item);
    }
  }

  function updateActive() {
    for (let i = 0; i < dropdown.children.length; i++)
      dropdown.children[i].classList.toggle('is-active', i === activeIndex);
    const active = dropdown.children[activeIndex];
    if (active) {
      trigger.setAttribute('aria-activedescendant', active.id);
      if (active.offsetTop < dropdown.scrollTop)
        dropdown.scrollTop = active.offsetTop;
      else if (active.offsetTop + active.offsetHeight > dropdown.scrollTop + dropdown.clientHeight)
        dropdown.scrollTop = active.offsetTop + active.offsetHeight - dropdown.clientHeight;
    } else {
      trigger.removeAttribute('aria-activedescendant');
    }
  }

  function open() {
    if (!dropdown.hidden || nativeSelect.disabled) return;
    renderOptions();
    if (!choices.length) return;
    wrapper.classList.add('is-open');
    dropdown.setAttribute('aria-hidden', 'false');
    popup.open();
    updateActive();
  }

  function onKey(evt) {
    if (dropdown.hidden) {
      if (['Enter', ' ', 'ArrowDown', 'ArrowUp'].includes(evt.key)) {
        evt.preventDefault();
        open();
      }
      return;
    }
    if (evt.key === 'Enter' || evt.key === ' ') {
      evt.preventDefault();
      choose(choices[activeIndex]);
      return;
    }
    const next = {ArrowDown: activeIndex + 1, ArrowUp: activeIndex - 1, Home: 0, End: choices.length - 1};
    if (Object.hasOwn(next, evt.key)) {
      evt.preventDefault();
      activeIndex = Math.max(0, Math.min(next[evt.key], choices.length - 1));
      updateActive();
    }
  }

  dropdown.addEventListener('mousedown', evt => evt.preventDefault());
  trigger.addEventListener('click', evt => {
    evt.preventDefault();
    trigger.focus({preventScroll: true});
    dropdown.hidden ? open() : popup.close();
  });
  trigger.addEventListener('keydown', onKey);
  trigger.addEventListener('blur', popup.close);

  nativeSelect.addEventListener('change', syncText);
  selectViews.set(nativeSelect, () => {
    syncText();
    if (!dropdown.hidden) {
      popup.close();
      open();
    }
  });

  syncText();
}

export function enhanceAllSelects(root = document) {
  root.querySelectorAll('select').forEach(enhanceSelect);
}
