import { saveRemoteLayout } from '../storage.js';
import { RemoteEngineBtInput } from './engine_bt_input.js';
import { t, tf, tfHtml } from '../i18n.js';
import { escapeHtml } from '../html_escape.js';
import { keptValue } from '../app/binding_value.js';

export class RemoteEngineViews extends RemoteEngineBtInput {
  renderRemoteGrid() {
    const gridContainer = document.createElement('div');
    gridContainer.className = `remote-grid-5x8 ${this.editMode ? 'edit-mode' : ''}`;
    this.dragActive = false; /* a redraw during a drag ends it without its pointerup */

    const grid = this.activeLayout.grid || [];

    for (let i = 0; i < 40; i++) {
      const btn = grid[i];
      if (btn && this.isButtonValid(btn)) {
        gridContainer.appendChild(this.createGridButtonEl(btn, i));
      } else {
        const slotEl = document.createElement('div');
        slotEl.className = `grid-slot-empty ${this.editMode ? 'clickable' : ''}`;
        slotEl.setAttribute('data-slot', i);
        if (this.editMode) {
          slotEl.innerHTML = `<span class="slot-add-icon">+</span>`;
          slotEl.title = tf("tap_to_add_btn", { slot: i + 1 });
          slotEl.addEventListener('click', () => {
            if (this.consumeDragClick()) return;
            this.openSlotEditorModal(null, i);
          });
        }
        gridContainer.appendChild(slotEl);
      }
    }

    if (this.editMode) this.attachGridDrag(gridContainer);
    return gridContainer;
  }

  /* Edit mode: drag a button onto another slot. Onto a button the two swap places,
   * onto an empty slot the button moves there. A tap without movement still opens
   * the slot editor. Pointer events, so it works with a mouse and on touch screens. */
  attachGridDrag(gridContainer) {
    const THRESHOLD = 8;
    let drag = null;

    /* The slot under the pointer, looking through the button being dragged */
    const slotAt = (x, y) => {
      for (const hit of document.elementsFromPoint(x, y)) {
        const slot = hit.closest('[data-slot]');
        if (slot && gridContainer.contains(slot) && (!drag || slot !== drag.el)) return slot;
      }
      return null;
    };
    const clearTarget = () => {
      gridContainer.querySelectorAll('.drop-target').forEach(n => n.classList.remove('drop-target'));
    };
    const end = () => {
      if (!drag) return;
      const { el, pointerId } = drag;
      drag = null; /* first: the release below fires lostpointercapture */
      try { el.releasePointerCapture(pointerId); } catch {}
      el.classList.remove('dragging');
      el.style.transform = '';
      clearTarget();
      this.dragActive = false;
    };

    gridContainer.addEventListener('pointerdown', (e) => {
      if (e.button !== 0) return;
      if (drag && drag.active) return; /* a second finger does not take over the drag */
      const el = e.target.closest('.remote-btn[data-slot]');
      if (!el || !gridContainer.contains(el)) return;
      /* the page the press was on: render() names the next activity before its layout loads */
      drag = { el, pointerId: e.pointerId, from: Number(el.getAttribute('data-slot')),
               layout: this.activeLayout, scope: this.currentScope, targetId: this.currentTarget?.id,
               x0: e.clientX, y0: e.clientY, active: false };
      /* captured from the press on, so the release comes back here even outside the grid */
      try { el.setPointerCapture(e.pointerId); } catch {}
    });

    gridContainer.addEventListener('pointermove', (e) => {
      if (!drag || e.pointerId !== drag.pointerId) return;
      if (e.pointerType === 'mouse' && e.buttons === 0) { end(); return; } /* released unseen */
      const dx = e.clientX - drag.x0;
      const dy = e.clientY - drag.y0;
      if (!drag.active) {
        if (Math.hypot(dx, dy) < THRESHOLD) return;
        drag.active = true;
        this.dragActive = true; /* a click meanwhile (Enter, another finger) is not a tap */
        drag.el.classList.add('dragging');
      }
      drag.el.style.transform = `translate(${dx}px, ${dy}px)`;
      clearTarget();
      const target = slotAt(e.clientX, e.clientY);
      if (target && target !== drag.el) target.classList.add('drop-target');
    });

    gridContainer.addEventListener('pointerup', async (e) => {
      if (!drag || e.pointerId !== drag.pointerId) return;
      if (!drag.active) { end(); return; }
      const { from, layout, scope, targetId } = drag;
      const target = slotAt(e.clientX, e.clientY);
      end();
      this.dragClickUntil = Date.now() + 400; /* the click that follows the drop is not a tap */
      /* the page changed under the drag: another layout, or another activity or device whose
       * layout is still loading (it would be saved under the new key) */
      if (!target || layout !== this.activeLayout || scope !== this.currentScope ||
          targetId !== this.currentTarget?.id) return;
      const to = Number(target.getAttribute('data-slot'));
      if (!Number.isInteger(to) || to === from) return;
      await this.moveGridSlot(from, to);
    });

    const endOwn = (e) => { if (drag && e.pointerId === drag.pointerId) end(); };
    gridContainer.addEventListener('pointercancel', endOwn);
    gridContainer.addEventListener('lostpointercapture', endOwn);
  }

  consumeDragClick() {
    if (this.dragActive) return true;
    if (this.dragClickUntil && Date.now() < this.dragClickUntil) {
      this.dragClickUntil = 0;
      return true;
    }
    return false;
  }

  async moveGridSlot(from, to) {
    const grid = this.activeLayout.grid;
    if (!Array.isArray(grid)) return;
    while (grid.length < 40) grid.push(null);
    const moving = grid[from];
    grid[from] = grid[to] || null;
    grid[to] = moving || null;
    for (const i of [from, to]) {
      if (grid[i] && typeof grid[i] === 'object') grid[i].id = `btn_${Math.floor(i / 5)}_${i % 5}`;
    }
    try {
      await saveRemoteLayout(this.currentScope, this.currentTarget.id, this.activeLayout);
      await this.triggerHaptic();
    } finally {
      this.updateDOM(); /* the screen shows the grid as it is, also when the save failed */
    }
  }

  /* A button's command goes to Home Assistant (docs/API.md 12.3): a HomeAssistant device's
     command, or a Combined device's "ha" command (the inventory keeps both the device type and a
     Combined command's transport). The button's own pointer decides as on the Hub
     (find_device_command): its commandId when the device has a command stored with that id
     (a text; the inventory's number for a command without one is its place in the list, which
     the Hub never matches), else its transport when set, else any command of its name with
     transport "ha". A HomeAssistant device sends every command to Home Assistant, whatever the
     button's transport. */
  isHomeAssistantCommand(btn) {
    if (!btn) return false;
    const devs = [...(this.availableDevices || []), ...(this.selectableDevices || []), this.currentTarget];
    const dev = devs.find(d => d && String(d.id) === String(btn.deviceId));
    if (dev && String(dev.type || '').toLowerCase() === 'homeassistant') return true;
    const cmds = ((this.deviceCommandsMap && this.deviceCommandsMap[btn.deviceId]) || [])
      .filter(c => c && typeof c === 'object');
    const byId = btn.commandId ? cmds.find(c => typeof c.id === 'string' && c.id === String(btn.commandId)) : null;
    if (byId) return byId.transport === 'ha';
    if (btn.transport) return btn.transport === 'ha';
    return cmds.some(c => c.name === btn.command && c.transport === 'ha');
  }

  createGridButtonEl(btn, slotIndex) {
    const el = document.createElement('button');
    el.type = 'button';
    el.className = `remote-btn ${btn.variant ? 'btn-' + btn.variant : ''} ${this.editMode ? 'in-edit' : ''}`;
    el.setAttribute('data-slot', slotIndex);

    el.innerHTML = `
      <span class="btn-label">${escapeHtml(btn.label || btn.command || t('screen_btn_fallback'))}</span>
      ${this.editMode ? `<span class="btn-edit-badge">✎</span>` : ''}
    `;

    const isRepeatable = (btn.holdRepeat !== undefined)
      ? Boolean(btn.holdRepeat)
      : this.isRepeatableCommand(btn.command, btn.label);

    const btnOpts = {
      ...(btn.commandId ? { commandId: btn.commandId } : {}),
      ...(btn.transport ? { transport: btn.transport } : {}),
      ...(btn.plugin ? { plugin: btn.plugin } : {}),
      // the fixed value of a Home Assistant slider or select (docs/API.md 12.4), sent only for a
      // Home Assistant command: a value left on a button whose command is another one is ignored
      // (12.4), where the Hub would refuse a text (400) or pass an integer to a plugin (5.1)
      ...(btn.value !== undefined && btn.value !== null && this.isHomeAssistantCommand(btn)
        ? { value: btn.value } : {})
    };
    const holdCtrl = this.attachHoldToRepeat(
      el,
      async (action = 'press') => {
        if (btn.deviceId && btn.command && this.onSendCallback) {
          await this.onSendCallback(btn.deviceId, btn.command, action, btnOpts);
        }
      },
      isRepeatable
    );

    el.addEventListener('click', (e) => {
      e.stopPropagation();
      if (this.editMode) {
        if (this.consumeDragClick()) return;
        this.openSlotEditorModal(btn, slotIndex);
        return;
      }
      if (holdCtrl.hasFired()) {
        holdCtrl.resetFired();
        return;
      }
      if (!holdCtrl.hasMoved() && btn.deviceId && btn.command && this.onSendCallback) {
        this.triggerHaptic();
        el.classList.add('active-press');
        setTimeout(() => el.classList.remove('active-press'), 150);
        this.onSendCallback(btn.deviceId, btn.command, undefined, btnOpts);
      }
    });

    return el;
  }

  renderAllCommandsView() {
    const view = document.createElement('div');
    view.className = 'all-commands-panel';

    const searchInput = document.createElement('input');
    searchInput.type = 'text';
    searchInput.className = 'form-control cmd-search-input';
    searchInput.placeholder = t('placeholder_search_commands');
    searchInput.value = this.cmdSearchFilter;
    view.appendChild(searchInput);

    const listContainer = document.createElement('div');
    listContainer.className = 'commands-category-list';
    view.appendChild(listContainer);

    const targetDevices = this.getRelevantScopeDevices();

    const renderList = (filterText) => {
      listContainer.innerHTML = '';
      const q = filterText.trim().toLowerCase();

      targetDevices.forEach(dev => {
        const rawCmds = this.deviceCommandsMap[dev.id] || [];
        const filteredCmds = rawCmds.filter(c => {
          const name = String(c.name || c).toLowerCase();
          return !q || name.includes(q);
        });

        if (filteredCmds.length === 0 && q) return;

        const devSec = document.createElement('div');
        devSec.className = 'cmd-dev-section';

        if (targetDevices.length > 1) {
          const title = document.createElement('div');
          title.className = 'cmd-dev-header';
          title.textContent = `${dev.name || dev.label} (${filteredCmds.length})`;
          devSec.appendChild(title);
        }

        const chipsGrid = document.createElement('div');
        chipsGrid.className = 'cmds-grid';

        filteredCmds.forEach(c => {
          const cmdName = c.name || c;
          const cmdOpts = {
            ...(c.id ? { commandId: c.id } : {}),
            ...(c.transport ? { transport: c.transport } : {}),
            ...(c.plugin ? { plugin: c.plugin } : {})
          };
          const chip = document.createElement('button');
          chip.type = 'button';
          chip.className = 'btn btn-xs btn-ghost cmd-chip';
          chip.textContent = cmdName;

          const isRepeatable = this.isRepeatableCommand(cmdName);
          const holdCtrl = this.attachHoldToRepeat(
            chip,
            async (action = 'press') => {
              if (this.onSendCallback) {
                await this.onSendCallback(dev.id, cmdName, action, cmdOpts);
              }
            },
            isRepeatable
          );

          chip.addEventListener('click', async () => {
            if (holdCtrl.hasFired()) {
              holdCtrl.resetFired();
              return;
            }
            if (!holdCtrl.hasMoved() && this.onSendCallback) {
              await this.triggerHaptic();
              chip.classList.add('active-press');
              setTimeout(() => chip.classList.remove('active-press'), 150);
              this.onSendCallback(dev.id, cmdName, undefined, cmdOpts);
            }
          });
          chipsGrid.appendChild(chip);
        });

        devSec.appendChild(chipsGrid);
        listContainer.appendChild(devSec);
      });

      if (listContainer.children.length === 0) {
        listContainer.innerHTML = `<div class="muted text-center p-2 mini">${t('no_matching_commands')}</div>`;
      }
    };

    renderList(this.cmdSearchFilter);

    searchInput.addEventListener('input', (e) => {
      this.cmdSearchFilter = e.target.value;
      renderList(this.cmdSearchFilter);
    });

    return view;
  }

  renderKeypadView() {
    const view = document.createElement('div');
    view.className = 'keypad-panel';

    const numDevs = this.getDevicesWithNumbers();
    if (numDevs.length === 0) {
      view.innerHTML = `<div class="muted text-center p-2 mini">${t('no_keypad_commands')}</div>`;
      return view;
    }

    // Default to first device in activity based on order
    if (!this.selectedKeypadDeviceId || !numDevs.some(d => String(d.id) === String(this.selectedKeypadDeviceId))) {
      this.selectedKeypadDeviceId = numDevs[0].id;
    }

    const currentDev = numDevs.find(d => String(d.id) === String(this.selectedKeypadDeviceId)) || numDevs[0];
    const cmds = this.deviceCommandsMap[currentDev.id] || [];

    const findNumCmd = (num) => {
      const match = cmds.find(c => {
        const n = String(c.name || c).toLowerCase().replace(/[\s_\-]/g, '');
        return n === String(num) || n === `number${num}` || n === `num${num}` || n === `digit${num}`;
      });
      return match ? (match.name || match) : String(num);
    };

    if (numDevs.length > 1) {
      const selectBar = document.createElement('div');
      selectBar.className = 'keypad-select-bar';
      selectBar.innerHTML = `
        <label class="keypad-select-label">${t('target_device')}</label>
        <select class="form-control keypad-dev-select">
          ${numDevs.map(d => `<option value="${escapeHtml(d.id)}" ${String(d.id) === String(currentDev.id) ? 'selected' : ''}>${escapeHtml(d.name || d.label)} (${escapeHtml(d.model || d.id)})</option>`).join('')}
        </select>
      `;

      const selectEl = selectBar.querySelector('select');
      selectEl.addEventListener('change', () => {
        this.selectedKeypadDeviceId = selectEl.value;
        this.updateDOM();
      });

      view.appendChild(selectBar);
    }

    const keys = [
      '1', '2', '3',
      '4', '5', '6',
      '7', '8', '9',
      '', '0', ''
    ];

    const grid = document.createElement('div');
    grid.className = 'keypad-grid';

    keys.forEach(k => {
      if (k === '') {
        const spacer = document.createElement('div');
        spacer.className = 'btn-spacer';
        grid.appendChild(spacer);
      } else {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'remote-btn num-key-btn';
        btn.textContent = k;
        btn.addEventListener('click', async () => {
          await this.triggerHaptic();
          btn.classList.add('active-press');
          setTimeout(() => btn.classList.remove('active-press'), 150);
          if (currentDev && this.onSendCallback) {
            const actualCmd = findNumCmd(k);
            this.onSendCallback(currentDev.id, actualCmd);
          }
        });
        grid.appendChild(btn);
      }
    });

    view.appendChild(grid);
    return view;
  }


  openSlotEditorModal(btn, slotIndex) {
    let modal = document.getElementById('buttonEditorModal');
    if (!modal) {
      modal = document.createElement('div');
      modal.id = 'buttonEditorModal';
      modal.className = 'modal-backdrop';
      document.body.appendChild(modal);
    }

    const isEdit = !!btn && this.isButtonValid(btn);
    const allowedDevices = this.currentScope === 'device'
      ? (this.currentTarget ? [this.currentTarget] : [])
      : this.availableDevices;

    let initialDevId = isEdit ? btn.deviceId : (allowedDevices[0] ? allowedDevices[0].id : '');
    if (!allowedDevices.some(d => String(d.id) === String(initialDevId))) {
      initialDevId = allowedDevices[0] ? allowedDevices[0].id : '';
    }

    const devOptions = allowedDevices.map(d =>
      `<option value="${escapeHtml(d.id)}" ${String(d.id) === String(initialDevId) ? 'selected' : ''}>${escapeHtml(d.name || d.label)} (${escapeHtml(d.model || d.id)})</option>`
    ).join('');

    const cmds = this.deviceCommandsMap[initialDevId] || [];
    const currentCmd = isEdit ? btn.command : '';
    const cmdOptions = cmds.map(c => {
      const name = c.name || c;
      return `<option value="${escapeHtml(name)}" ${name === currentCmd ? 'selected' : ''}>${escapeHtml(name)}</option>`;
    }).join('');

    const row = Math.floor(slotIndex / 5) + 1;
    const col = (slotIndex % 5) + 1;

    modal.innerHTML = `
      <div class="modal-card">
        <div class="modal-header">
          <h3>${isEdit ? t('customize_button') : t('add_button')} (${tfHtml('row_col_format', { row: row, col: col })})</h3>
          <button type="button" class="btn btn-ghost btn-sm" id="btnModalClose">✕</button>
        </div>
        <div class="modal-body">
          <div class="form-group">
            <label>${t('target_device')} ${this.currentScope === 'device' ? `<span class="mini muted">${t('current_device_label')}</span>` : ''}</label>
            <select id="editBtnDevice" class="form-control" ${this.currentScope === 'device' ? 'disabled' : ''}>
              ${devOptions || `<option value="">${t('no_devices_avail')}</option>`}
            </select>
          </div>
          <div class="form-group">
            <label>${t('cmd_function')}</label>
            <select id="editBtnCommand" class="form-control">
              ${cmdOptions || `<option value="">${t('no_commands_avail')}</option>`}
            </select>
          </div>
          <div class="form-group">
            <label>${t('button_label')}</label>
            <input type="text" id="editBtnLabel" class="form-control" value="${escapeHtml(isEdit ? (btn.label || '') : '')}" placeholder="${t('placeholder_btn_label')}">
          </div>
          <div class="form-group">
            <label>${t('color_accent')}</label>
            <select id="editBtnVariant" class="form-control">
              <option value="" ${!isEdit || !btn.variant ? 'selected' : ''}>${t('variant_dark')}</option>
              <option value="primary" ${isEdit && btn.variant === 'primary' ? 'selected' : ''}>${t('variant_primary')}</option>
              <option value="accent" ${isEdit && btn.variant === 'accent' ? 'selected' : ''}>${t('variant_accent')}</option>
              <option value="warning" ${isEdit && btn.variant === 'warning' ? 'selected' : ''}>${t('variant_warning')}</option>
              <option value="danger" ${isEdit && btn.variant === 'danger' ? 'selected' : ''}>${t('variant_danger')}</option>
            </select>
          </div>
          <div class="form-group">
            <label>${t('hold_repeat', 'Hold Repeat')}</label>
            <select id="editBtnHoldRepeat" class="form-control">
              <option value="auto" ${!isEdit || btn.holdRepeat === undefined ? 'selected' : ''}>${this.isRepeatableCommand(currentCmd, isEdit ? btn.label : '') ? t('hold_repeat_auto_repeat') : t('hold_repeat_auto_single')}</option>
              <option value="yes" ${isEdit && btn.holdRepeat === true ? 'selected' : ''}>${t('hold_repeat_enabled')}</option>
              <option value="no" ${isEdit && btn.holdRepeat === false ? 'selected' : ''}>${t('hold_repeat_disabled')}</option>
            </select>
          </div>
        </div>
        <div class="modal-footer">
          ${btn ? `<button type="button" class="btn btn-danger btn-sm" id="btnModalDelete">${t('clear_slot')}</button>` : ''}
          <div style="flex:1;"></div>
          <button type="button" class="btn btn-secondary btn-sm" id="btnModalCancel">${t('cancel')}</button>
          <button type="button" class="btn btn-primary btn-sm" id="btnModalSave">${t('save')}</button>
        </div>
      </div>
    `;
    modal.style.display = 'flex';

    const devSelect = modal.querySelector('#editBtnDevice');
    const cmdSelect = modal.querySelector('#editBtnCommand');
    const labelInput = modal.querySelector('#editBtnLabel');
    const holdRepeatSelect = modal.querySelector('#editBtnHoldRepeat');
    const saveBtn = modal.querySelector('#btnModalSave');

    const updateHoldRepeatOption = () => {
      if (holdRepeatSelect && holdRepeatSelect.options[0]) {
        const rep = this.isRepeatableCommand(cmdSelect.value, labelInput.value);
        holdRepeatSelect.options[0].textContent = rep ? t('hold_repeat_auto_repeat') : t('hold_repeat_auto_single');
      }
    };

    const updateSaveState = () => {
      saveBtn.disabled = !cmdSelect.value;
      updateHoldRepeatOption();
    };
    updateSaveState();

    devSelect.addEventListener('change', () => {
      const newDevId = devSelect.value;
      const newCmds = this.deviceCommandsMap[newDevId] || [];
      cmdSelect.innerHTML = newCmds.map(c => {
        const name = c.name || c;
        return `<option value="${escapeHtml(name)}">${escapeHtml(name)}</option>`;
      }).join('') || `<option value="">${t('no_commands_avail')}</option>`;
      if (cmdSelect.value) {
        labelInput.value = cmdSelect.value;
      } else {
        labelInput.value = '';
      }
      updateSaveState();
    });

    cmdSelect.addEventListener('change', () => {
      if (!labelInput.value || labelInput.value === currentCmd) {
        labelInput.value = cmdSelect.value;
      }
      updateSaveState();
    });

    labelInput.addEventListener('input', updateHoldRepeatOption);

    const closeModal = () => { modal.style.display = 'none'; };
    modal.querySelector('#btnModalClose').addEventListener('click', closeModal);
    modal.querySelector('#btnModalCancel').addEventListener('click', closeModal);

    const deleteBtn = modal.querySelector('#btnModalDelete');
    if (deleteBtn) {
      deleteBtn.addEventListener('click', async () => {
        this.activeLayout.grid[slotIndex] = null;
        await saveRemoteLayout(this.currentScope, this.currentTarget.id, this.activeLayout);
        closeModal();
        this.updateDOM();
      });
    }

    saveBtn.addEventListener('click', async () => {
      const chosenDevId = this.currentScope === 'device' ? this.currentTarget.id : devSelect.value;
      const chosenCmd = cmdSelect.value;
      if (!chosenDevId || !chosenCmd) {
        alert(t('select_device_cmd'));
        return;
      }

      const holdVal = modal.querySelector('#editBtnHoldRepeat')?.value;
      let holdRepeat;
      if (holdVal === 'yes') holdRepeat = true;
      else if (holdVal === 'no') holdRepeat = false;

      this.activeLayout.grid[slotIndex] = {
        id: `btn_${slotIndex}`,
        deviceId: chosenDevId,
        command: chosenCmd,
        label: labelInput.value.trim() || chosenCmd,
        variant: modal.querySelector('#editBtnVariant').value,
        ...(holdRepeat !== undefined ? { holdRepeat } : {}),
        // the fixed value of a Home Assistant slider or select (docs/API.md 12.4): no field
        // here sets one, the button keeps it while it names the same device and command
        ...keptValue(btn, chosenDevId, chosenCmd)
      };

      await saveRemoteLayout(this.currentScope, this.currentTarget.id, this.activeLayout);
      closeModal();
      this.updateDOM();
    });
  }
}
