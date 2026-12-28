// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Andrea Mastellone
//
// Captions box: above all windows (fullscreen ones too), draggable; the bottom right
// corner resizes it, the gear at the top right opens the preferences. From the keyboard
// (shortcut, see extension.js): arrows = move, Shift+arrows = resize, Enter = confirm,
// Esc = cancel.
// Shows the latest final lines and, below them, the provisional line; the text is
// anchored to the bottom and older lines leave through the top.

import Clutter from 'gi://Clutter';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import Mtk from 'gi://Mtk';
import Pango from 'gi://Pango';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import {gettext as _} from 'resource:///org/gnome/shell/extensions/extension.js';

const MAX_LINES = 50;   // final lines kept in memory
const GRIP_PX = 24;     // side of the corner area that resizes
const MIN_W = 320;
const MIN_LINES = 1;
const DEFAULT_LINES = 3;
const KEY_STEP = 20;    // pixels per arrow key press
const KEY_FINE_STEP = 2; // with Ctrl
const KEY_WIDTH_STEP = 40;

// Container that anchors its child to the bottom and clips what overflows at the top.
const BottomClip = GObject.registerClass(
class BottomClip extends St.Widget {
    _init(child) {
        super._init({x_expand: true, y_expand: true, clip_to_allocation: true});
        this._child = child;
        this.add_child(child);
    }

    vfunc_get_preferred_width(_forHeight) {
        return [0, 0];
    }

    vfunc_get_preferred_height(_forWidth) {
        return [0, 0];
    }

    vfunc_allocate(box) {
        this.set_allocation(box);
        const w = box.get_width();
        const h = box.get_height();
        const [, natH] = this._child.get_preferred_height(w);
        const childBox = new Clutter.ActorBox();
        childBox.set_origin(0, h - natH);
        childBox.set_size(w, natH);
        this._child.allocate(childBox);
    }
});

export const CaptionsBox = GObject.registerClass({
    Signals: {'geometry-changed': {}, 'settings-requested': {}},
}, class CaptionsBox extends St.Widget {
    _init() {
        super._init({
            style_class: 'supertitle-box',
            reactive: true,
            track_hover: true,
            layout_manager: new Clutter.BinLayout(),
            visible: false,
            accessible_name: _('Captions'),
        });

        this._lines = [];
        this._confirmed = ''; // provisional line: final part...
        this._tentative = ''; // ...and the part that may still change
        this._placeholder = '';
        this._placed = false;
        this._lineCount = null;
        this._saved = null;     // saved geometry, applied when first shown
        this._unredirectOff = false;
        this._drag = null;
        this._grab = null;
        this._kbd = null;       // keyboard mode: {saved, focus}

        this._label = new St.Label({style_class: 'supertitle-text'});
        const text = this._label.clutter_text;
        text.line_wrap = true;
        text.line_wrap_mode = Pango.WrapMode.WORD_CHAR;
        text.ellipsize = Pango.EllipsizeMode.NONE;
        this.add_child(new BottomClip(this._label));

        // corner grip: three diagonal strokes, visible on hover
        this._grip = new St.DrawingArea({
            style_class: 'supertitle-grip',
            x_expand: true,
            y_expand: true,
            x_align: Clutter.ActorAlign.END,
            y_align: Clutter.ActorAlign.END,
            opacity: 0,
            // from the edge of the text towards the outer corner, inside the padding
            translation_x: 12,
            translation_y: 6,
        });
        this._grip.connect('repaint', area => {
            const cr = area.get_context();
            const [w, h] = area.get_surface_size();
            cr.setSourceRGBA(1, 1, 1, 0.7);
            cr.setLineWidth(1.5);
            for (const k of [1 / 3, 2 / 3, 1]) {
                cr.moveTo(w, h * (1 - k));
                cr.lineTo(w * (1 - k), h);
            }
            cr.stroke();
            cr.$dispose();
        });
        this.add_child(this._grip);

        // gear at the top right: opens the preferences; visible on hover
        this._gear = new St.Button({
            style_class: 'supertitle-settings',
            child: new St.Icon({icon_name: 'emblem-system-symbolic', icon_size: 16}),
            accessible_name: _('Preferences'),
            x_expand: true,
            y_expand: true,
            x_align: Clutter.ActorAlign.END,
            y_align: Clutter.ActorAlign.START,
            opacity: 0,
            // in the top right padding, like the grip at the bottom
            translation_x: 15,
            translation_y: -7,
        });
        this._gear.connect('clicked', () => this.emit('settings-requested'));
        this.add_child(this._gear);

        // keyboard mode hint, at the top center
        this._hint = new St.Label({
            style_class: 'supertitle-hint',
            x_expand: true,
            y_expand: true,
            x_align: Clutter.ActorAlign.CENTER,
            y_align: Clutter.ActorAlign.START,
            visible: false,
        });
        this._hint.clutter_text.line_wrap = true;  // narrow box: wrap
        this.add_child(this._hint);
        this.connect('key-press-event', (_a, event) => this._onKeyPress(event));
        this.connect('key-focus-out', () => this.endKeyboardMode(true));

        this.connect('notify::hover', () => this._showControls(this.hover || !!this._drag || !!this._kbd));

        this._pan = new Clutter.PanGesture({
            begin_threshold: 0,
            required_button: Clutter.BUTTON_PRIMARY,
        });
        // a press on the gear is a click, not the start of a drag
        this._pan.connect('should-handle-sequence', (_g, event) => !this._inGear(...event.get_coords()));
        this._pan.connect('recognize', () => {
            const {x, y} = this._pan.get_centroid_abs();
            this._beginDrag(x, y);
        });
        this._pan.connect('pan-update', () => {
            const {x, y} = this._pan.get_centroid_abs();
            this._updateDrag(x, y);
        });
        this._pan.connect('end', () => this._endDrag());
        this._pan.connect('cancel', () => this._endDrag());
        this.add_action(this._pan);

        this._motion = new Clutter.MotionController();
        this._motion.connect('motion', (_c, _sprite, x, y) => {
            if (!this._drag)
                this._updateCursor(x, y);
        });
        this._motion.connect('leave', () => {
            if (!this._drag)
                this.set_cursor_type(Clutter.CursorType.INHERIT);
        });
        this.add_action(this._motion);

        this.connect('destroy', () => {
            this.endKeyboardMode(false);
            this._endDrag();
            this._setUnredirect(true);
        });
    }

    // ---- content

    /** Engine state: 'off' | 'starting' | 'on'. */
    setState(state) {
        if (state === 'off') {
            this._setShown(false);
            this.clear();
            return;
        }
        this._placeholder = state === 'starting' ? _('Starting captions…') : _('Listening…');
        this._setShown(true);
        this._render();
    }

    clear() {
        this._lines = [];
        this._confirmed = this._tentative = '';
        this._render();
    }

    setPartial(confirmed, tentative) {
        // the two parts join without a separator: trim only the ends of the whole line
        this._confirmed = confirmed.trimStart();
        this._tentative = this._confirmed ? tentative.trimEnd() : tentative.trim();
        if (!this._tentative)
            this._confirmed = this._confirmed.trimEnd();
        this._render();
    }

    addLine(text) {
        const line = text.trim();
        if (line) {
            this._lines.push(line);
            if (this._lines.length > MAX_LINES)
                this._lines.splice(0, this._lines.length - MAX_LINES);
        }
        this._confirmed = this._tentative = '';
        this._render();
    }

    _render() {
        const esc = s => GLib.markup_escape_text(s, -1);
        const parts = this._lines.map(esc);
        // final words in white, words that may still change in gray
        if (this._confirmed || this._tentative) {
            parts.push(esc(this._confirmed) +
                (this._tentative ? `<span foreground="#a8a8a8">${esc(this._tentative)}</span>` : ''));
        }
        if (!parts.length && this._placeholder)
            parts.push(`<span foreground="#a0a0a0" style="italic">${esc(this._placeholder)}</span>`);
        // St gives the label its color as an attribute starting at index 0, which wins over a
        // span starting there too: an invisible word joiner in front lets that span's color
        // apply. Escaped text never starts with '<'.
        let markup = parts.join('\n');
        if (markup.startsWith('<'))
            markup = `\u2060${markup}`;
        this._label.clutter_text.set_markup(markup);
    }

    // ---- visibility

    _setShown(shown) {
        if (shown === this.visible)
            return;
        if (!shown) {
            this.endKeyboardMode(true);
            this._endDrag();
        }
        if (shown && !this._placed) {
            if (this._saved)
                this.setGeometry(...this._saved);
            else
                this._placeDefault();
        }
        this.visible = shown;
        // Without this a fullscreen application using direct scanout would cover it.
        this._setUnredirect(!shown);
    }

    _setUnredirect(enabled) {
        if (!enabled && !this._unredirectOff) {
            global.compositor.disable_unredirect();
            this._unredirectOff = true;
        } else if (enabled && this._unredirectOff) {
            global.compositor.enable_unredirect();
            this._unredirectOff = false;
        }
    }

    // ---- position and size

    /** [x, y, width, height] */
    getGeometry() {
        return [this.x, this.y, this.width, this.height].map(Math.round);
    }

    setGeometry(x, y, w, h) {
        this._placed = true;
        const [cw, ch] = this._clampSize(x, y, w, h);
        this.set_size(cw, ch);
        this._lineCount = this._linesFor(ch);
        this.set_position(...this._clampPosition(x, y, cw, ch));
    }

    /** Saved geometry [x, y, w, h] (clamped to the monitor when first shown). */
    restoreGeometry(geometry) {
        this._saved = geometry?.length === 4 ? geometry : null;
        if (this._saved && this.visible)
            this.setGeometry(...this._saved);
    }

    /** Moves back to the bottom center. */
    resetGeometry() {
        this._saved = null;
        this._placed = false;
        if (this.visible)
            this._placeDefault();
    }

    /** Text size (points) and background opacity (0–1); keeps the number of lines. */
    setAppearance(fontPt, opacity) {
        // lines measured with the previous font (even if the text scaling has changed)
        const lines = this._placed ? this._lineCount ?? this._linesFor(this.height) : 0;
        this.set_style(`background-color: rgba(0, 0, 0, ${opacity.toFixed(2)});`);
        this._label.set_style(`font-size: ${fontPt}pt;`);
        if (lines) {
            const {lineH, extra} = this._metrics();
            const [x, y, w] = this.getGeometry();
            this.setGeometry(x, y, w, lines * lineH + extra);
            this.emit('geometry-changed');
        }
    }

    _linesFor(h, {lineH, extra} = this._metrics()) {
        return Math.max(MIN_LINES, Math.round((h - extra) / lineH));
    }

    // Height of one line and fixed vertical space, with the font of the current style.
    _metrics() {
        this.ensure_style();
        this._label.ensure_style();
        const text = this._label.clutter_text;
        text.set_text('Ag');
        const [, one] = this._label.get_preferred_height(-1);
        text.set_text('Ag\nAg');
        const [, two] = this._label.get_preferred_height(-1);
        // get_text() has no markup: rebuild the text (colors, italic) from the lines
        this._render();
        const lineH = Math.max(1, two - one);
        return {lineH, extra: one - lineH + this.get_theme_node().get_vertical_padding()};
    }

    // Height that holds a whole number of lines (no line cut in half).
    _snapHeight(h, metrics = this._metrics()) {
        return Math.round(this._linesFor(h, metrics) * metrics.lineH + metrics.extra);
    }

    _placeDefault() {
        const m = Main.layoutManager.primaryMonitor;
        if (!m)
            return;
        const w = Math.min(1100, Math.round(m.width * 0.6));
        const {lineH, extra} = this._metrics();
        const h = Math.round(DEFAULT_LINES * lineH + extra);
        this.setGeometry(m.x + Math.round((m.width - w) / 2),
            m.y + m.height - h - Math.round(m.height * 0.08), w, h);
    }

    _monitorFor(x, y, w, h) {
        const rect = new Mtk.Rectangle({x, y, width: Math.max(1, w), height: Math.max(1, h)});
        const i = global.display.get_monitor_index_for_rect(rect);
        return Main.layoutManager.monitors[i] ?? Main.layoutManager.primaryMonitor;
    }

    _clampSize(x, y, w, h) {
        const m = this._monitorFor(x, y, w, h);
        const metrics = this._metrics();
        let sh = this._snapHeight(Math.min(h, m.height), metrics);
        while (sh > m.height && sh > metrics.lineH)
            sh = this._snapHeight(sh - metrics.lineH, metrics);
        return [Math.round(Math.max(MIN_W, Math.min(w, m.width))), sh];
    }

    _clampPosition(x, y, w, h) {
        const m = this._monitorFor(x, y, w, h);
        return [
            Math.round(Math.max(m.x, Math.min(x, m.x + m.width - w))),
            Math.round(Math.max(m.y, Math.min(y, m.y + m.height - h))),
        ];
    }

    _showControls(shown) {
        for (const actor of [this._grip, this._gear]) {
            actor.ease({
                opacity: shown ? 255 : 0,
                duration: 150,
                mode: Clutter.AnimationMode.EASE_OUT_QUAD,
            });
        }
    }

    _inGear(x, y) {
        const [gx, gy] = this._gear.get_transformed_position();
        const [gw, gh] = this._gear.get_transformed_size();
        return x >= gx && x < gx + gw && y >= gy && y < gy + gh;
    }

    _inGrip(x, y) {
        return x >= this.x + this.width - GRIP_PX && y >= this.y + this.height - GRIP_PX;
    }

    _updateCursor(x, y) {
        let cursor = Clutter.CursorType.MOVE;
        if (this._inGear(x, y))
            cursor = Clutter.CursorType.POINTING_HAND;
        else if (this._inGrip(x, y))
            cursor = Clutter.CursorType.SE_RESIZE;
        this.set_cursor_type(cursor);
    }

    // ---- keyboard

    /** Keyboard mode: arrows = move, Shift+arrows = resize. Only when visible. */
    beginKeyboardMode() {
        if (!this.visible || this._drag)
            return false;
        if (this._kbd)
            return true;
        const hint = _('Arrows: move · Shift+arrows: resize · Enter: done · Esc: cancel');
        this._kbd = {saved: this.getGeometry(), focus: global.stage.get_key_focus()};
        this._hint.text = hint;
        this._hint.show();
        this.add_style_class_name('supertitle-keyboard');
        this._showControls(true);
        // on focus the screen reader reads the name of the box and the visible hint
        this.can_focus = true;
        this._grab = global.stage.grab(this);
        this.grab_key_focus();
        return true;
    }

    /** Leaves keyboard mode; commit = keep the new geometry (and save it). */
    endKeyboardMode(commit) {
        const k = this._kbd;
        if (!k)
            return;
        this._kbd = null;
        if (!commit)
            this.setGeometry(...k.saved);
        this._hint.hide();
        this.remove_style_class_name('supertitle-keyboard');
        this.can_focus = false;
        this._grab?.dismiss();
        this._grab = null;
        if (global.stage.get_key_focus() === this)
            global.stage.set_key_focus(k.focus?.mapped ? k.focus : null);
        this._showControls(this.hover);
        if (commit)
            this.emit('geometry-changed');
    }

    _onKeyPress(event) {
        if (!this._kbd)
            return Clutter.EVENT_PROPAGATE;
        const sym = event.get_key_symbol();
        const state = event.get_state();
        const shift = (state & Clutter.ModifierType.SHIFT_MASK) !== 0;
        const step = (state & Clutter.ModifierType.CONTROL_MASK) !== 0 ? KEY_FINE_STEP : KEY_STEP;
        const [x, y, w, h] = this.getGeometry();
        const lineH = () => this._metrics().lineH;
        switch (sym) {
        case Clutter.KEY_Return:
        case Clutter.KEY_KP_Enter:
        case Clutter.KEY_ISO_Enter:
        case Clutter.KEY_space:
            this.endKeyboardMode(true);
            break;
        case Clutter.KEY_Escape:
            this.endKeyboardMode(false);
            break;
        case Clutter.KEY_Left:
        case Clutter.KEY_KP_Left:
            if (shift)
                this.setGeometry(x, y, w - KEY_WIDTH_STEP, h);
            else
                this.setGeometry(x - step, y, w, h);
            break;
        case Clutter.KEY_Right:
        case Clutter.KEY_KP_Right:
            if (shift)
                this.setGeometry(x, y, w + KEY_WIDTH_STEP, h);
            else
                this.setGeometry(x + step, y, w, h);
            break;
        case Clutter.KEY_Up:
        case Clutter.KEY_KP_Up:
            if (shift)
                this.setGeometry(x, y, w, h - lineH());
            else
                this.setGeometry(x, y - step, w, h);
            break;
        case Clutter.KEY_Down:
        case Clutter.KEY_KP_Down:
            if (shift)
                this.setGeometry(x, y, w, h + lineH());
            else
                this.setGeometry(x, y + step, w, h);
            break;
        }
        return Clutter.EVENT_STOP;
    }

    // Absolute stage coordinates (the box is a direct child of uiGroup).
    _beginDrag(x, y) {
        this.endKeyboardMode(true);
        const [bx, by, w, h] = this.getGeometry();
        this._drag = {x, y, bx, by, w, h, resize: this._inGrip(x, y), metrics: this._metrics()};
        this.set_cursor_type(this._drag.resize
            ? Clutter.CursorType.SE_RESIZE : Clutter.CursorType.MOVE);
        this._grab = global.stage.grab(this);
    }

    _updateDrag(x, y) {
        const d = this._drag;
        if (!d)
            return;
        const dx = x - d.x;
        const dy = y - d.y;
        if (d.resize) {
            const m = this._monitorFor(d.bx, d.by, d.w, d.h);
            const w = Math.max(MIN_W, Math.min(d.w + dx, m.x + m.width - d.bx));
            let h = this._snapHeight(d.h + dy, d.metrics);
            while (h > m.y + m.height - d.by && h > d.metrics.lineH)
                h = this._snapHeight(h - d.metrics.lineH, d.metrics);
            this.set_size(Math.round(w), h);
        } else {
            this.set_position(...this._clampPosition(d.bx + dx, d.by + dy, d.w, d.h));
        }
    }

    _endDrag() {
        if (!this._drag)
            return;
        this._drag = null;
        this._grab?.dismiss();
        this._grab = null;
        this.set_cursor_type(Clutter.CursorType.INHERIT);
        this._lineCount = this._linesFor(this.height);
        if (!this.hover)
            this._showControls(false);
        this.emit('geometry-changed');
    }
});
