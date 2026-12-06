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

package com.sun.prism.es2;

import com.sun.prism.Presentable;
import com.sun.prism.PresentableState;
import com.sun.prism.es2.GLPixelFormat.Attributes;

/**
 * EGL on a render node of the GPU, through GBM, for the GTK 4 glass
 * (-Dglass.platform=gtk4) on Wayland. Its windows have no native window to
 * draw to: the contexts render without a surface into framebuffer objects,
 * and the frames reach the windows as dma-bufs (see ES2DmaBufSwapChain).
 * <p>
 * The render node is the first one with a hardware EGL implementation, or
 * the one given with -Dprism.es2.device=PATH.
 */
class LinuxEGLGBMFactory extends LinuxGLFactory {

    private static native void nSetRenderNode(String path);

    public LinuxEGLGBMFactory() {
        loadNativeLib("prism_es2_egl");
        String device = System.getProperty("prism.es2.device");
        if (device != null && !device.isEmpty()) {
            nSetRenderNode(device);
        }
    }

    @Override
    GLContext createGLContext(long nativeCtxInfo) {
        return new LinuxEGLContext(nativeCtxInfo);
    }

    @Override
    GLContext createGLContext(GLDrawable drawable, GLPixelFormat pixelFormat,
            GLContext shareCtx, boolean vSyncRequest) {
        return new LinuxEGLContext(drawable, pixelFormat, vSyncRequest);
    }

    @Override
    GLDrawable createDummyGLDrawable(GLPixelFormat pixelFormat) {
        return new LinuxEGLDrawable(pixelFormat);
    }

    @Override
    GLDrawable createGLDrawable(long nativeWindow, GLPixelFormat pixelFormat) {
        // No native windows: a drawable without a surface
        return new LinuxEGLDrawable(pixelFormat);
    }

    @Override
    GLPixelFormat createGLPixelFormat(long nativeScreen, Attributes attributes) {
        return new LinuxEGLPixelFormat(nativeScreen, attributes);
    }

    @Override
    Presentable createPresentable(ES2Context context, PresentableState pState) {
        // No native window: the frames are presented as dma-bufs or pixels
        return new LinuxEGLDmaBufSwapChain(context, pState);
    }

    @Override
    boolean isVsyncSupported() {
        // There is no surface to swap: the compositor paces the frames
        return false;
    }

    /** Whether the frames can be presented as dma-bufs. */
    boolean isDmaBufExportSupported() {
        return LinuxEGLDmaBuf.isExportSupported(nativeCtxInfo);
    }

    /** Whether the compositor can wait for the rendering through sync files. */
    boolean isSyncFileSupported() {
        return LinuxEGLDmaBuf.isSyncFileSupported(nativeCtxInfo);
    }
}
