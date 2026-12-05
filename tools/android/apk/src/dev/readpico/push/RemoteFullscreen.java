/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：40 批补充一 —— 全屏媒体窗口判定（纯逻辑，零 Android 依赖）。
 *
 * 为什么两个条件缺一不可：
 *   - 只看 bounds：几乎所有正常 App 都铺满可视区，overlay 会在每次窗口变化时乱撤；
 *   - 只看类名：信息流里的预览播放器也带 SurfaceView，会在列表页误撤。
 * 同时成立才算「正在看全屏视频」。类名只用于判断，不进日志、不读文本。
 *
 * English: fullscreen-media predicate - maximized bounds AND a video-surface class.
 * Either condition alone produces false positives; both together mean "watching".
 */
package dev.readpico.push;

import java.util.List;

public final class RemoteFullscreen {

    private RemoteFullscreen() { }

    /** 窗口是否铺满可视区（宽 2%、高 10% 容差：状态栏/导航栏可以还在）。 */
    public static boolean maximized(int[] b, int w, int h) {
        if (b == null || b.length < 4 || w <= 0 || h <= 0) return false;
        final int dx = Math.max(1, w / 50);
        final int dy = Math.max(1, h / 10);
        return b[0] <= dx && b[2] >= w - dx && b[1] <= dy && b[3] >= h - dy;
    }

    /**
     * 全屏媒体：铺满可视区 + 存在视频表面类节点（VideoView/SurfaceView/TextureView，
     * H5 播放器也落在 Surface/Texture 上）。只传类名，不传文本。
     */
    public static boolean looksFullscreenVideo(int[] b, int w, int h, List<String> classes) {
        if (!maximized(b, w, h) || classes == null) return false;
        for (String c : classes) {
            if (c == null) continue;
            if (c.contains("Video") || c.contains("Surface") || c.contains("Texture")) return true;
        }
        return false;
    }
}
