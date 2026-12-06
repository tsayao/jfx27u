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

/**
 * A linear ARGB8888 buffer of the render node, which a window of the GTK 4
 * glass shows as a dma-buf: imported back as an EGL image, a texture is bound
 * to it, and a framebuffer object to the texture, into which the frames are
 * copied.
 */
final class LinuxEGLDmaBuf {

    static final int DRM_FORMAT_ARGB8888 = 0x34325241;
    /** The same buffer, whose alpha is ignored: for opaque frames. */
    static final int DRM_FORMAT_XRGB8888 = 0x34325258;
    static final long DRM_FORMAT_MOD_LINEAR = 0L;

    private static native boolean nIsExportSupported(long nativeCtxInfo);
    private static native boolean nIsSyncFileSupported(long nativeCtxInfo);
    private static native long nCreate(long nativeCtxInfo, int width, int height);
    private static native boolean nBindTexture(long nativeDmaBuf);
    private static native int nGetFd(long nativeDmaBuf);
    private static native int nGetStride(long nativeDmaBuf);
    private static native boolean nAttachRenderingFence(long nativeCtxInfo, long nativeDmaBuf);
    private static native void nDispose(long nativeCtxInfo, long nativeDmaBuf);

    final int width;
    final int height;
    private final GLContext context;
    private long nativeDmaBuf;
    private int texture;
    private int fbo;

    private LinuxEGLDmaBuf(GLContext context, int width, int height) {
        this.context = context;
        this.width = width;
        this.height = height;
    }

    static boolean isExportSupported(long nativeFactoryCtxInfo) {
        return nIsExportSupported(nativeFactoryCtxInfo);
    }

    static boolean isSyncFileSupported(long nativeFactoryCtxInfo) {
        return nIsSyncFileSupported(nativeFactoryCtxInfo);
    }

    /**
     * Creates a buffer, with the context current, or returns null if it
     * cannot be created or rendered to.
     */
    static LinuxEGLDmaBuf create(GLContext context, int width, int height) {
        LinuxEGLDmaBuf buffer = new LinuxEGLDmaBuf(context, width, height);
        if (buffer.init()) {
            return buffer;
        }
        buffer.dispose();
        return null;
    }

    private boolean init() {
        nativeDmaBuf = nCreate(context.getNativeCtxInfo(), width, height);
        if (nativeDmaBuf == 0) {
            return false;
        }
        int savedTexture = context.getBoundTexture();
        texture = context.genAndBindTexture();
        boolean bound = nBindTexture(nativeDmaBuf);
        context.setBoundTexture(savedTexture);
        if (!bound) {
            return false;
        }
        int savedFBO = context.getBoundFBO();
        fbo = context.createFBO(texture);
        context.bindFBO(savedFBO);
        return fbo != 0;
    }

    int fd() {
        return nGetFd(nativeDmaBuf);
    }

    int stride() {
        return nGetStride(nativeDmaBuf);
    }

    int fbo() {
        return fbo;
    }

    /**
     * Makes the readers of the buffer wait for the rendering submitted so
     * far, through a sync file attached to the dma-buf.
     *
     * @return false when the sync file cannot be created or attached: the
     *     caller waits for the GPU instead
     */
    boolean attachRenderingFence() {
        return nAttachRenderingFence(context.getNativeCtxInfo(), nativeDmaBuf);
    }

    /** Releases the framebuffer, the texture, the EGL image and the buffer, with the context current. */
    void dispose() {
        if (fbo != 0) {
            context.deleteFBO(fbo);
            fbo = 0;
        }
        if (texture != 0) {
            context.deleteTexture(texture);
            texture = 0;
        }
        if (nativeDmaBuf != 0) {
            nDispose(context.getNativeCtxInfo(), nativeDmaBuf);
            nativeDmaBuf = 0;
        }
    }
}
