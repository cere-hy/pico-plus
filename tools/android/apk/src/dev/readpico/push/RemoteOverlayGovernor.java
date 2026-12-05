/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：40 批补充一 —— overlay 的全屏挂起/恢复判定（纯逻辑）。
 *
 * 病灶：网格焦点框与鼠标准星都是 TYPE_ACCESSIBILITY_OVERLAY 全局窗口，不会因为
 * 用户按 PAGE 打开了全屏视频就自己消失——看着视频，屏上飘着一堆框。
 *
 * 口径：全屏进入 → 撤（HIDE）并记住「挂起」；全屏退出 → 恢复（SHOW）一次。
 * 挂起期间按键语义全部保留（PLAY/PAUSE/BACK/音量仍有效），会话不退出；恢复时
 * 旧框还能画，但缓存标脏，下一次方向键必须重扫。
 *
 * 为什么抽成纯类：HIDE/SHOW 必须成对且无残留，这正好是宿主能逐事件咬住的序列。
 *
 * English: pure governor for hiding/restoring the overlay across fullscreen video.
 * HIDE on entering fullscreen, SHOW exactly once on exit; never a dangling pair.
 */
package dev.readpico.push;

public final class RemoteOverlayGovernor {

    public enum Op { NONE, HIDE, SHOW }

    private boolean suspended;

    /**
     * 一次窗口变化。active = 会话还开着；visible = overlay 当前在屏上；
     * fullscreen = 焦点窗口覆盖整屏。
     */
    public Op onWindow(boolean active, boolean visible, boolean fullscreen) {
        if (!active) {
            suspended = false;
            return Op.NONE;
        }
        if (fullscreen) {
            if (!suspended) {
                suspended = true;
                // 只有在屏上才需要撤；扫描中/已撤时只记挂起，不发多余指令。
                return visible ? Op.HIDE : Op.NONE;
            }
            return Op.NONE;
        }
        if (suspended) {
            suspended = false;
            return Op.SHOW;
        }
        return Op.NONE;
    }

    public boolean suspended() { return suspended; }

    public void reset() { suspended = false; }
}
