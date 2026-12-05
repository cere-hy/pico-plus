/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：39 批 —— 网格确认（CONFIRM）的一次点击编排（纯逻辑，零 Android 依赖）。
 *
 * 36 批的血证在这里被写死：`DELIVER` 只证明「交了桥」，`dispatchGesture` 返回 false
 * 系统也照样「接收」了调用。网格确认是**唯一**能拿到系统真实答复的动作——
 * `performAction(ACTION_CLICK)` 返回 boolean。所以：
 *   · 返回值必须入日志（`GRID click rc=true/false`），DELIVER 不作证据；
 *   · 返回值只是「系统收到了这次点击」，**不等于界面起反应**——验收仍以肉眼为准。
 *
 * 失效重试（39 批令 §三）：焦点框对应的节点可能已在两次动作之间被回收（列表滚动、
 * 自动播放换页）。此时一次点击拿不到节点（null），重扫一次再点一次；两次都不行就
 * 放弃并提示，绝不无限重试——无限重试在真机上等于「按一下乱点三下」。
 *
 * English: CONFIRM orchestration. ACTION_CLICK's boolean is the only real reply the
 * system gives; it goes into the log. A gone node earns exactly one rescan and one
 * retry, then the caller shows a hint.
 */
package dev.readpico.push;

public final class RemoteGridConfirm {

    /** 一次点击尝试：返回 ACTION_CLICK 的返回值；null = 焦点框已找不到对应节点。 */
    public interface Click {
        Boolean click(RemoteNodeScan.Box box);
    }

    /** 重扫一次（同步语义：返回时树已重新抓取，缓存已更新）。 */
    public interface Rescan {
        void rescan();
    }

    /** 结果：成功与否、尝试次数、入日志的一行。 */
    public static final class Outcome {
        public final boolean ok;
        public final int attempts;
        public final String log;

        Outcome(boolean ok, int attempts, String log) {
            this.ok = ok;
            this.attempts = attempts;
            this.log = log;
        }

        /** 给用户看的一行（只在失败时用；成功不打扰）。 */
        public String hint() {
            if (ok) return "";
            return attempts >= 2 ? "确认失败：目标已失效（重扫后仍点不到）"
                                 : "确认失败：系统拒绝点击（rc=false）";
        }
    }

    private RemoteGridConfirm() { }

    /**
     * 点一次焦点框；节点失效则重扫一次、再点一次。
     * 两条失败路径分开记：rc=false 是「系统拒绝」，rc=none 是「根本没点到节点」——
     * 真机上这两种要分开查（前者多为遮挡/不可点，后者多为树已换）。
     */
    public static Outcome run(RemoteNodeScan.Box box, Click click, Rescan rescan) {
        int attempts = 1;
        Boolean rc = click == null ? null : click.click(box);
        if (rc == null) {
            if (rescan != null) rescan.rescan();
            attempts = 2;
            rc = click == null ? null : click.click(box);
        }
        final boolean ok = Boolean.TRUE.equals(rc);
        final String log = "GRID click rc=" + (rc == null ? "none" : rc.toString())
                + (attempts == 2 ? " retry=1" : "");
        return new Outcome(ok, attempts, log);
    }
}
