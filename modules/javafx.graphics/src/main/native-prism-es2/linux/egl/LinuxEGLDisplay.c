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
 * The EGL display of the pipeline (prism_es2_egl), used only by the GTK 4
 * glass on Wayland: the display of a render node, through GBM. The windows
 * have no native window to draw to, so the context renders without a surface
 * into framebuffer objects, and the frames reach the windows as dma-bufs (see
 * LinuxEGLDmaBuf.c). The display is opened once and shared by the pixel
 * formats and the contexts.
 */

#include <jni.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "../PrismES2Defs.h"
#include "LinuxEGLDisplay.h"

#include <fcntl.h>
#include <unistd.h>
#include "com_sun_prism_es2_LinuxEGLGBMFactory.h"

#define MAX_RENDER_NODES 8

static struct gbm_device *gbmDevice = NULL;
static int drmFd = -1;
static EGLDisplay gbmDisplay = EGL_NO_DISPLAY;
static char *forcedRenderNode = NULL;

struct gbm_device *prismEGLGetGbmDevice() {
    return gbmDevice;
}

static EGLDisplay getGbmPlatformDisplay(struct gbm_device *device) {
    const char *extensions = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (extensions == NULL) {
        return EGL_NO_DISPLAY;
    }
    if (strstr(extensions, "EGL_KHR_platform_gbm") == NULL
            && strstr(extensions, "EGL_MESA_platform_gbm") == NULL) {
        return EGL_NO_DISPLAY;
    }

    PFNEGLGETPLATFORMDISPLAYPROC getPlatformDisplay =
            (PFNEGLGETPLATFORMDISPLAYPROC) eglGetProcAddress("eglGetPlatformDisplay");
    if (getPlatformDisplay != NULL) {
        EGLDisplay d = getPlatformDisplay(EGL_PLATFORM_GBM_KHR, device, NULL);
        if (d != EGL_NO_DISPLAY) {
            return d;
        }
    }

    PFNEGLGETPLATFORMDISPLAYEXTPROC getPlatformDisplayEXT =
            (PFNEGLGETPLATFORMDISPLAYEXTPROC) eglGetProcAddress("eglGetPlatformDisplayEXT");
    if (getPlatformDisplayEXT != NULL) {
        return getPlatformDisplayEXT(EGL_PLATFORM_GBM_KHR, device, NULL);
    }
    return EGL_NO_DISPLAY;
}

/*
 * Whether the device of the display is a software rasterizer, which is slower
 * than the software pipeline of Prism, as far as EGL_EXT_device_query tells.
 */
static jboolean isSoftwareDisplay(EGLDisplay d) {
    const char *clientExtensions = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (clientExtensions == NULL || strstr(clientExtensions, "EGL_EXT_device_query") == NULL) {
        return JNI_FALSE;
    }
    PFNEGLQUERYDISPLAYATTRIBEXTPROC queryDisplayAttrib =
            (PFNEGLQUERYDISPLAYATTRIBEXTPROC) eglGetProcAddress("eglQueryDisplayAttribEXT");
    PFNEGLQUERYDEVICESTRINGEXTPROC queryDeviceString =
            (PFNEGLQUERYDEVICESTRINGEXTPROC) eglGetProcAddress("eglQueryDeviceStringEXT");
    if (queryDisplayAttrib == NULL || queryDeviceString == NULL) {
        return JNI_FALSE;
    }
    EGLAttrib device = 0;
    if (!queryDisplayAttrib(d, EGL_DEVICE_EXT, &device) || device == 0) {
        return JNI_FALSE;
    }
    const char *deviceExtensions = queryDeviceString((EGLDeviceEXT) device, EGL_EXTENSIONS);
    return deviceExtensions != NULL && strstr(deviceExtensions, "EGL_MESA_device_software") != NULL;
}

/*
 * Opens GBM and EGL on a render node, and keeps them when EGL can be
 * initialized there with surfaceless contexts and is not a software
 * rasterizer.
 */
static jboolean tryRenderNode(const char *node) {
    int fd = open(node, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        return JNI_FALSE;
    }
    struct gbm_device *device = gbm_create_device(fd);
    if (device == NULL) {
        close(fd);
        return JNI_FALSE;
    }
    EGLDisplay d = getGbmPlatformDisplay(device);
    if (d == EGL_NO_DISPLAY || !eglInitialize(d, NULL, NULL)) {
        gbm_device_destroy(device);
        close(fd);
        return JNI_FALSE;
    }
    const char *extensions = eglQueryString(d, EGL_EXTENSIONS);
    if (extensions == NULL || strstr(extensions, "EGL_KHR_surfaceless_context") == NULL) {
        fprintf(stderr, "Prism ES2 Warning: %s: EGL_KHR_surfaceless_context is not supported\n", node);
        eglTerminate(d);
        gbm_device_destroy(device);
        close(fd);
        return JNI_FALSE;
    }
    if (isSoftwareDisplay(d)) {
        eglTerminate(d);
        gbm_device_destroy(device);
        close(fd);
        return JNI_FALSE;
    }
    drmFd = fd;
    gbmDevice = device;
    gbmDisplay = d;
    return JNI_TRUE;
}

EGLDisplay prismEGLGetDisplay() {
    if (gbmDisplay != EGL_NO_DISPLAY) {
        return gbmDisplay;
    }
    if (forcedRenderNode != NULL) {
        if (!tryRenderNode(forcedRenderNode)) {
            fprintf(stderr, "Prism ES2 Error: cannot use EGL on %s\n", forcedRenderNode);
        }
        return gbmDisplay;
    }
    char node[32];
    for (int i = 0; i < MAX_RENDER_NODES; i++) {
        snprintf(node, sizeof(node), "/dev/dri/renderD%d", 128 + i);
        if (tryRenderNode(node)) {
            break;
        }
    }
    if (gbmDisplay == EGL_NO_DISPLAY) {
        fprintf(stderr, "Prism ES2 Error: no render node with a hardware EGL implementation\n");
    }
    return gbmDisplay;
}

/*
 * Class:     com_sun_prism_es2_LinuxEGLGBMFactory
 * Method:    nSetRenderNode
 * Signature: (Ljava/lang/String;)V
 */
JNIEXPORT void JNICALL Java_com_sun_prism_es2_LinuxEGLGBMFactory_nSetRenderNode
(JNIEnv *env, jclass class, jstring jnode) {
    if (forcedRenderNode != NULL) {
        free(forcedRenderNode);
        forcedRenderNode = NULL;
    }
    if (jnode == NULL) {
        return;
    }
    const char *node = (*env)->GetStringUTFChars(env, jnode, NULL);
    if (node != NULL) {
        forcedRenderNode = strdup(node);
        (*env)->ReleaseStringUTFChars(env, jnode, node);
    }
}
