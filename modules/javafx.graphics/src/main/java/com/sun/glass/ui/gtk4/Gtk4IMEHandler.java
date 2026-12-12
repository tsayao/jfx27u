/*
 * Copyright (c) 2026, Oracle and/or its affiliates. All rights reserved.
 * DO NOT ALTER OR REMOVE COPYRIGHT NOTICES OR THIS FILE HEADER.
 *
 * This code is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License version 2 only, as
 * published by the Free Software Foundation.  Oracle designates this
 * particular file as subject to the "Classpath" exception as provided
 * by Oracle in the LICENSE file that accompanied this code.
 *
 * This code is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
 * version 2 for more details (a copy is included in the LICENSE file that
 * accompanied this code).
 *
 * You should have received a copy of the GNU General Public License version
 * 2 along with this work; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 * Please contact Oracle, 500 Oracle Parkway, Redwood Shores, CA 94065 USA
 * or visit www.oracle.com if you need additional information or have any
 * questions.
 */
package com.sun.glass.ui.gtk4;

import com.sun.glass.ui.View;
import com.sun.glass.ui.gtk4.wrappers.GdkDisplay;
import com.sun.glass.ui.gtk4.wrappers.GdkEvent;
import com.sun.glass.ui.gtk4.wrappers.GdkRectangle;
import com.sun.glass.ui.gtk4.wrappers.GtkIMContext;
import com.sun.glass.ui.gtk4.wrappers.GtkIMMulticontext;
import com.sun.glass.ui.gtk4.wrappers.GtkWidget;

import java.lang.foreign.MemorySegment;
import java.lang.invoke.MethodHandles;

/**
 * Input method support for a view, following the GTK 3 toolkit.
 * <p>
 * The context lives as long as the view is attached to its window, and only
 * loses the focus when the input method is disabled: GTK still uses it after
 * a commit, whose handler may move the focus to a node without input method.
 */
final class Gtk4IMEHandler {

    private static final Gtk4Log.Category IME = Gtk4Log.Category.IME;

    // Whether GTK had the time to get the text input of the compositor
    private static boolean textInputReady;

    private final Gtk4View view;
    private final GtkWidget clientWidget;
    // The handlers of the context, released with it
    private Gtk4SignalHelper signals;
    private GtkIMContext imContext;
    private boolean imeEnabled;
    private boolean imeOnPreedit;
    private boolean imeOnKeyEvent;
    private boolean imeInPreeditWindow;
    private boolean imeSendKeypress;

    Gtk4IMEHandler(Gtk4View view, GtkWidget clientWidget) {
        this.view = view;
        this.clientWidget = clientWidget;
    }

    void enableOrResetIME() {
        Gtk4Log.log(IME, "enableOrResetIME: enabled=%b onPreedit=%b", imeEnabled, imeOnPreedit);
        if (imeOnPreedit && imContext != null) {
            imContext.focusOut();
        }
        if (imContext == null) {
            imContext = GtkIMMulticontext.create();
            imContext.setClientWidget(clientWidget);
            imContext.setUsePreedit(true);
            signals = new Gtk4SignalHelper(MethodHandles.lookup());
            signals.connect(imContext, "preedit-start", this, "onPreeditStart", void.class, GtkIMContext.class);
            signals.connect(imContext, "preedit-changed", this, "onPreeditChanged", void.class, GtkIMContext.class);
            signals.connect(imContext, "preedit-end", this, "onPreeditEnd", void.class, GtkIMContext.class);
            signals.connect(imContext, "commit", this, "onCommit", void.class, GtkIMContext.class, String.class);
        }
        imContext.reset();
        awaitTextInput();
        imContext.focusIn();
        imeOnPreedit = false;
        imeEnabled = true;
        imeOnKeyEvent = false;
        imeInPreeditWindow = false;
    }

    /**
     * Waits, the first time, for the text input of the compositor, which the
     * reset of the first context asked for. Until GTK has it, a context that
     * loses the focus stays its current one, even once it is freed, and GTK
     * crashes when the text input enters the window (GTK 4.24).
     */
    private static void awaitTextInput() {
        if (!textInputReady) {
            textInputReady = true;
            GdkDisplay.getDefault().sync();
        }
    }

    void disable() {
        Gtk4Log.log(IME, "disable");
        // First, as losing the focus ends the preedit, which is not for the view any more
        imeEnabled = false;
        imeOnPreedit = false;
        imeSendKeypress = false;
        if (imContext != null) {
            imContext.focusOut();
        }
    }

    /**
     * Releases the context, when the view is detached or its window destroyed.
     * This may be called from a handler of the context, which GTK uses after
     * it: the context, and its widget, are released later.
     */
    void dispose() {
        disable();
        if (imContext == null) {
            return;
        }
        signals.release();
        signals = null;
        GtkIMContext context = imContext;
        imContext = null;
        clientWidget.ref();
        Gtk4Application.releaseLater(() -> {
            context.setClientWidget(null);
            context.unref();
            clientWidget.unref();
        });
    }

    boolean isEnabled() {
        return imeEnabled;
    }

    void focusIn() {
        if (imContext != null) {
            imContext.focusIn();
        }
    }

    void focusOut() {
        if (imContext != null) {
            imContext.focusOut();
        }
    }

    /**
     * Passes a key event to the input method.
     *
     * @return whether the input method consumed the event
     */
    boolean filter(GdkEvent event) {
        if (!imeEnabled || event == null || event.isNull()) {
            return false;
        }
        imeOnKeyEvent = true;
        imeInPreeditWindow = imeOnPreedit;
        boolean filtered = imContext.filterKeypress(event);
        imeOnKeyEvent = false;
        if (filtered && imeSendKeypress) {
            // A commit of the key's own character: deliver the key event instead
            imeSendKeypress = false;
            return false;
        }
        Gtk4Log.log(IME, "filter: filtered=%b onPreedit=%b", filtered, imeOnPreedit);
        return filtered;
    }

    @SuppressWarnings("unused")
    void onPreeditStart(GtkIMContext context) {
        if (!imeEnabled) {
            return;
        }
        Gtk4Log.log(IME, "onPreeditStart");
        imeOnPreedit = true;
    }

    @SuppressWarnings("unused")
    void onPreeditChanged(GtkIMContext context) {
        if (!imeEnabled) {
            return;
        }
        imeOnPreedit = true;
        updateCaretPos();
        String[] text = new String[1];
        int[] cursor = new int[1];
        imContext.getPreeditString(text, MemorySegment.NULL, cursor);
        Gtk4Log.log(IME, "onPreeditChanged: text='%s' cursor=%d", text[0], cursor[0]);
        view.notifyInputMethodLinux(text[0] != null ? text[0] : "", 0, cursor[0], View.IME_ATTR_INPUT);
    }

    @SuppressWarnings("unused")
    void onPreeditEnd(GtkIMContext context) {
        Gtk4Log.log(IME, "onPreeditEnd");
        imeOnPreedit = false;
    }

    @SuppressWarnings("unused")
    void onCommit(GtkIMContext context, String str) {
        if (!imeEnabled || str == null) {
            return;
        }
        Gtk4Log.log(IME, "onCommit: '%s' inPreeditWindow=%b onKeyEvent=%b",
                str, imeInPreeditWindow, imeOnKeyEvent);
        if (imeInPreeditWindow || !imeOnKeyEvent) {
            view.notifyInputMethodLinux(str, str.length(), str.length(), (byte) 0);
        } else {
            imeSendKeypress = true;
        }
    }

    private void updateCaretPos() {
        double[] pos = view.getInputMethodCandidatePosition(0);
        if (pos != null && pos.length >= 2) {
            imContext.setCursorLocation(new GdkRectangle((int) pos[0], (int) pos[1], 0, 0));
        }
    }
}
