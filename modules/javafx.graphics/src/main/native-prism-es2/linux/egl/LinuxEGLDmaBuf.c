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

/*
 * Linear buffers of the render node, which the windows of the GTK 4 glass
 * show as dma-bufs: each is imported back as an EGL image, to which a
 * texture is bound, and the texture to a framebuffer object, into which the
 * frames are copied.
 */

#include <jni.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/dma-buf.h>

#include "../PrismES2Defs.h"
#include "LinuxEGLDisplay.h"
#include "com_sun_prism_es2_LinuxEGLDmaBuf.h"

#ifndef DRM_FORMAT_ARGB8888
#define DRM_FORMAT_ARGB8888 0x34325241
#endif

#ifndef DMA_BUF_IOCTL_IMPORT_SYNC_FILE
struct dma_buf_import_sync_file {
    __u32 flags;
    __s32 fd;
};
#define DMA_BUF_IOCTL_IMPORT_SYNC_FILE _IOW(DMA_BUF_BASE, 3, struct dma_buf_import_sync_file)
#endif

extern const char* eglGetErrorString(EGLint error);

typedef struct {
    struct gbm_bo *bo;
    EGLImageKHR image;
    int fd;
    int stride;
    int width;
    int height;
} DmaBufInfo;

static PFNEGLCREATEIMAGEKHRPROC pEglCreateImageKHR = NULL;
static PFNEGLDESTROYIMAGEKHRPROC pEglDestroyImageKHR = NULL;
typedef void (*PrismEGLImageTargetTexture2DProc)(GLenum target, void *image);
static PrismEGLImageTargetTexture2DProc pGlEGLImageTargetTexture2DOES = NULL;
static PFNEGLCREATESYNCKHRPROC pEglCreateSyncKHR = NULL;
static PFNEGLDESTROYSYNCKHRPROC pEglDestroySyncKHR = NULL;
static PFNEGLDUPNATIVEFENCEFDANDROIDPROC pEglDupNativeFenceFDANDROID = NULL;

static jboolean loadProcs() {
    if (pEglCreateImageKHR == NULL) {
        pEglCreateImageKHR = (PFNEGLCREATEIMAGEKHRPROC) eglGetProcAddress("eglCreateImageKHR");
        pEglDestroyImageKHR = (PFNEGLDESTROYIMAGEKHRPROC) eglGetProcAddress("eglDestroyImageKHR");
        pGlEGLImageTargetTexture2DOES = (PrismEGLImageTargetTexture2DProc)
                eglGetProcAddress("glEGLImageTargetTexture2DOES");
        pEglCreateSyncKHR = (PFNEGLCREATESYNCKHRPROC) eglGetProcAddress("eglCreateSyncKHR");
        pEglDestroySyncKHR = (PFNEGLDESTROYSYNCKHRPROC) eglGetProcAddress("eglDestroySyncKHR");
        pEglDupNativeFenceFDANDROID = (PFNEGLDUPNATIVEFENCEFDANDROIDPROC)
                eglGetProcAddress("eglDupNativeFenceFDANDROID");
    }
    return pEglCreateImageKHR != NULL && pEglDestroyImageKHR != NULL
            && pGlEGLImageTargetTexture2DOES != NULL;
}

/*
 * Class:     com_sun_prism_es2_LinuxEGLDmaBuf
 * Method:    nIsExportSupported
 * Signature: (J)Z
 */
JNIEXPORT jboolean JNICALL Java_com_sun_prism_es2_LinuxEGLDmaBuf_nIsExportSupported
(JNIEnv *env, jclass class, jlong nativeCtxInfo) {
    ContextInfo *ctxInfo = (ContextInfo *) jlong_to_ptr(nativeCtxInfo);
    if (ctxInfo == NULL || ctxInfo->glExtensionStr == NULL || ctxInfo->eglExtensionStr == NULL
            || prismEGLGetGbmDevice() == NULL) {
        return JNI_FALSE;
    }
    return isExtensionSupported(ctxInfo->glExtensionStr, "GL_OES_EGL_image")
            && isExtensionSupported(ctxInfo->eglExtensionStr, "EGL_KHR_image_base")
            && isExtensionSupported(ctxInfo->eglExtensionStr, "EGL_EXT_image_dma_buf_import")
            && loadProcs();
}

/*
 * Class:     com_sun_prism_es2_LinuxEGLDmaBuf
 * Method:    nIsSyncFileSupported
 * Signature: (J)Z
 */
JNIEXPORT jboolean JNICALL Java_com_sun_prism_es2_LinuxEGLDmaBuf_nIsSyncFileSupported
(JNIEnv *env, jclass class, jlong nativeCtxInfo) {
    ContextInfo *ctxInfo = (ContextInfo *) jlong_to_ptr(nativeCtxInfo);
    if (ctxInfo == NULL || ctxInfo->eglExtensionStr == NULL) {
        return JNI_FALSE;
    }
    return isExtensionSupported(ctxInfo->eglExtensionStr, "EGL_ANDROID_native_fence_sync")
            && isExtensionSupported(ctxInfo->eglExtensionStr, "EGL_KHR_fence_sync")
            && loadProcs()
            && pEglCreateSyncKHR != NULL && pEglDestroySyncKHR != NULL
            && pEglDupNativeFenceFDANDROID != NULL;
}

/*
 * Allocates a linear ARGB8888 buffer and imports it as an EGL image.
 *
 * Class:     com_sun_prism_es2_LinuxEGLDmaBuf
 * Method:    nCreate
 * Signature: (JII)J
 */
JNIEXPORT jlong JNICALL Java_com_sun_prism_es2_LinuxEGLDmaBuf_nCreate
(JNIEnv *env, jclass class, jlong nativeCtxInfo, jint width, jint height) {
    ContextInfo *ctxInfo = (ContextInfo *) jlong_to_ptr(nativeCtxInfo);
    struct gbm_device *device = prismEGLGetGbmDevice();
    if (ctxInfo == NULL || device == NULL || width <= 0 || height <= 0 || !loadProcs()) {
        return 0;
    }

    DmaBufInfo *info = (DmaBufInfo *) calloc(1, sizeof(DmaBufInfo));
    if (info == NULL) {
        return 0;
    }
    info->fd = -1;
    info->image = EGL_NO_IMAGE_KHR;
    info->width = width;
    info->height = height;

    info->bo = gbm_bo_create(device, (uint32_t) width, (uint32_t) height, DRM_FORMAT_ARGB8888,
                             GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
    if (info->bo == NULL) {
        free(info);
        return 0;
    }
    info->fd = gbm_bo_get_fd(info->bo);
    info->stride = (int) gbm_bo_get_stride(info->bo);
    if (info->fd < 0) {
        gbm_bo_destroy(info->bo);
        free(info);
        return 0;
    }

    EGLint attribs[] = {
        EGL_WIDTH, width,
        EGL_HEIGHT, height,
        EGL_LINUX_DRM_FOURCC_EXT, DRM_FORMAT_ARGB8888,
        EGL_DMA_BUF_PLANE0_FD_EXT, info->fd,
        EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0,
        EGL_DMA_BUF_PLANE0_PITCH_EXT, info->stride,
        EGL_NONE
    };
    info->image = pEglCreateImageKHR(ctxInfo->eglDisplay, EGL_NO_CONTEXT,
                                     EGL_LINUX_DMA_BUF_EXT, (EGLClientBuffer) NULL, attribs);
    if (info->image == EGL_NO_IMAGE_KHR) {
        fprintf(stderr, "Prism ES2 Error: cannot import a dma-buf [%s]\n",
                eglGetErrorString(eglGetError()));
        close(info->fd);
        gbm_bo_destroy(info->bo);
        free(info);
        return 0;
    }
    return ptr_to_jlong(info);
}

/*
 * Binds the EGL image of the buffer to the texture bound to GL_TEXTURE_2D.
 *
 * Class:     com_sun_prism_es2_LinuxEGLDmaBuf
 * Method:    nBindTexture
 * Signature: (J)Z
 */
JNIEXPORT jboolean JNICALL Java_com_sun_prism_es2_LinuxEGLDmaBuf_nBindTexture
(JNIEnv *env, jclass class, jlong nativeDmaBuf) {
    DmaBufInfo *info = (DmaBufInfo *) jlong_to_ptr(nativeDmaBuf);
    if (info == NULL || pGlEGLImageTargetTexture2DOES == NULL) {
        return JNI_FALSE;
    }
    while (glGetError() != GL_NO_ERROR) {
    }
    pGlEGLImageTargetTexture2DOES(GL_TEXTURE_2D, (void *) info->image);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return glGetError() == GL_NO_ERROR;
}

/*
 * Class:     com_sun_prism_es2_LinuxEGLDmaBuf
 * Method:    nGetFd
 * Signature: (J)I
 */
JNIEXPORT jint JNICALL Java_com_sun_prism_es2_LinuxEGLDmaBuf_nGetFd
(JNIEnv *env, jclass class, jlong nativeDmaBuf) {
    DmaBufInfo *info = (DmaBufInfo *) jlong_to_ptr(nativeDmaBuf);
    return info != NULL ? info->fd : -1;
}

/*
 * Class:     com_sun_prism_es2_LinuxEGLDmaBuf
 * Method:    nGetStride
 * Signature: (J)I
 */
JNIEXPORT jint JNICALL Java_com_sun_prism_es2_LinuxEGLDmaBuf_nGetStride
(JNIEnv *env, jclass class, jlong nativeDmaBuf) {
    DmaBufInfo *info = (DmaBufInfo *) jlong_to_ptr(nativeDmaBuf);
    return info != NULL ? info->stride : 0;
}

/*
 * Makes the readers of the buffer wait for the rendering submitted so far,
 * through a sync file of a native fence attached to the dma-buf. Flushes the
 * commands.
 *
 * Class:     com_sun_prism_es2_LinuxEGLDmaBuf
 * Method:    nAttachRenderingFence
 * Signature: (JJ)Z
 */
JNIEXPORT jboolean JNICALL Java_com_sun_prism_es2_LinuxEGLDmaBuf_nAttachRenderingFence
(JNIEnv *env, jclass class, jlong nativeCtxInfo, jlong nativeDmaBuf) {
    ContextInfo *ctxInfo = (ContextInfo *) jlong_to_ptr(nativeCtxInfo);
    DmaBufInfo *info = (DmaBufInfo *) jlong_to_ptr(nativeDmaBuf);
    if (ctxInfo == NULL || info == NULL || pEglCreateSyncKHR == NULL
            || pEglDestroySyncKHR == NULL || pEglDupNativeFenceFDANDROID == NULL) {
        return JNI_FALSE;
    }

    EGLint attribs[] = { EGL_NONE };
    EGLSyncKHR sync = pEglCreateSyncKHR(ctxInfo->eglDisplay, EGL_SYNC_NATIVE_FENCE_ANDROID, attribs);
    if (sync == EGL_NO_SYNC_KHR) {
        return JNI_FALSE;
    }
    // The fence is created when the commands are flushed
    glFlush();
    int syncFd = pEglDupNativeFenceFDANDROID(ctxInfo->eglDisplay, sync);
    pEglDestroySyncKHR(ctxInfo->eglDisplay, sync);
    if (syncFd < 0) {
        return JNI_FALSE;
    }

    struct dma_buf_import_sync_file request;
    request.flags = DMA_BUF_SYNC_WRITE;
    request.fd = syncFd;
    int result = ioctl(info->fd, DMA_BUF_IOCTL_IMPORT_SYNC_FILE, &request);
    close(syncFd);
    return result == 0 ? JNI_TRUE : JNI_FALSE;
}

/*
 * Releases the EGL image, the dma-buf and the buffer. The texture and the
 * framebuffer object are deleted by the caller.
 *
 * Class:     com_sun_prism_es2_LinuxEGLDmaBuf
 * Method:    nDispose
 * Signature: (JJ)V
 */
JNIEXPORT void JNICALL Java_com_sun_prism_es2_LinuxEGLDmaBuf_nDispose
(JNIEnv *env, jclass class, jlong nativeCtxInfo, jlong nativeDmaBuf) {
    ContextInfo *ctxInfo = (ContextInfo *) jlong_to_ptr(nativeCtxInfo);
    DmaBufInfo *info = (DmaBufInfo *) jlong_to_ptr(nativeDmaBuf);
    if (info == NULL) {
        return;
    }
    if (info->image != EGL_NO_IMAGE_KHR && ctxInfo != NULL && pEglDestroyImageKHR != NULL) {
        pEglDestroyImageKHR(ctxInfo->eglDisplay, info->image);
    }
    if (info->fd >= 0) {
        close(info->fd);
    }
    if (info->bo != NULL) {
        gbm_bo_destroy(info->bo);
    }
    free(info);
}

