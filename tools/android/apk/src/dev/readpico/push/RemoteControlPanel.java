/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：000-43 批 `.32` 遥控件 —— 注入式自测面板（34 批续：降为订阅显示层）。
 *
 * 34 批续的病根是「分派挂在面板内」：`remotePanel == null` 时遥控帧被静默丢弃，
 * 只有打开本面板才动。现在解析/分派/投递全部搬到常驻的 RemoteEventRouter，
 * 本类只剩四件 UI 事：
 *  ① 注入假事件（九种事件按钮，走 router.inject，与真实链路同一条分派代码）
 *  ② 查看最近 N 条分派日志（router.getLogs）
 *  ③ 显示能力位三态（媒体 / 无障碍 / 连接）
 *  ④ 清空日志
 *
 * 订阅关系：show() 注册 RemoteEventRouter.Listener 刷新显示；onDismiss 注销。
 * 注册与否只影响「看不看得到」，不影响帧是否被分派——面板销毁后手机照常响应。
 *
 * 开关与默认值（开工令 §二·4）：遥控默认关闭（SharedPreferences 缺省 false）。
 * 开启前显式能力探测 + 文本提示，绝不默认弹授权框——无障碍是系统级敏感权限。
 *
 * English: injected self-test panel, now a subscriber only. Parsing/dispatch/delivery
 * live in RemoteEventRouter; show() subscribes for display, onDismiss unsubscribes.
 */
package dev.readpico.push;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.SharedPreferences;
import android.provider.Settings;
import android.text.TextUtils;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import com.cere.readpico.wallpaper.RemoteCapability;
import com.cere.readpico.wallpaper.RemoteEventProto;

public final class RemoteControlPanel {

    private static final String PREF = "remote";
    private static final String KEY_ENABLED = "enabled";

    private final Context ctx;
    private final RemoteEventRouter router;
    private AlertDialog dialog;
    private TextView capsView;
    private TextView guideView;
    private TextView logView;
    /** 38 批：遥控总开关按钮（此前只 addView 不设文案，是面板里唯一的空白按钮）。 */
    private Button toggleView;
    /** 48-R3：翻页跨度切档按钮（A/B/C），真机不重编译即可切。 */
    private Button spanView;

    /** 订阅句柄：show() 注册、onDismiss 注销，必须成对。 */
    private RemoteEventRouter.Listener subscription;

    public RemoteControlPanel(Context ctx, RemoteEventRouter router) {
        this.ctx = ctx;
        this.router = router;
        // 开关默认关闭：读缺省 false，绝不因首次启动而打开/弹框。
        // 能力位由 MainActivity 装配时写入 router（媒体壳 / 无障碍运行态各自独立）。
        SharedPreferences sp = ctx.getSharedPreferences(PREF, Context.MODE_PRIVATE);
        router.setEnabled(sp.getBoolean(KEY_ENABLED, false));
        // 48-R4：翻页跨度档位冷启动恢复（默认 A=0.4h；上次切过的档位跨重启保留）。
        SharedPreferences spanSp = ctx.getSharedPreferences(
                com.cere.readpico.wallpaper.RemoteSwipeGeometry.PREF_NAME, Context.MODE_PRIVATE);
        com.cere.readpico.wallpaper.RemoteSwipeGeometry.setSpanIndex(
                spanSp.getInt(com.cere.readpico.wallpaper.RemoteSwipeGeometry.PREF_SPAN_KEY,
                        com.cere.readpico.wallpaper.RemoteSwipeGeometry.SWIPE_SPAN_DEFAULT));
    }

    /**
     * 无障碍服务是否已由用户在系统设置手动开启（声明态，只探测、不申请）。
     * 000-44：此值**只用于引导文案**，不再参与能力显示或分派判定。
     */
    public boolean isA11yEnabled() {
        try {
            String raw = Settings.Secure.getString(ctx.getContentResolver(),
                    Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES);
            if (TextUtils.isEmpty(raw)) return false;
            return raw.contains(RemoteGestureService.COMPONENT);
        } catch (Throwable t) {
            return false;
        }
    }

    /**
     * 无障碍排查：跳系统无障碍设置。返回后由 3 秒绑定超时 + holder 监听共同刷新提示。
     * 只做引导，不硬检测受限设置（Android 13+ 无可靠状态查询 API）。
     */
    private void openAccessibilitySettings() {
        try {
            ctx.startActivity(new android.content.Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS)
                    .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (Throwable t) {
            Toast.makeText(ctx, "无法打开系统设置：" + t, Toast.LENGTH_SHORT).show();
            return;
        }
        // 绑定超时 3 秒：系统绑定稍慢时不误报；3 秒后仍空则按声明态给「受限设置」或「请开启」。
        uiHandler.postDelayed(new Runnable() {
            @Override public void run() { refresh(); }
        }, 3000);
    }

    public void setConnected(boolean v) {
        // 面板只是显示层；断连基线清理由 MainActivity 对 router 统一执行。
        router.setConnected(v);
    }

    public boolean isEnabled() { return router.isEnabled(); }

    /** 开关：持久化 + 同步到路由层。开启时仅文本提示能力现状，不弹授权框、不跳设置页。 */
    public void setEnabled(boolean v) {
        router.setEnabled(v);
        ctx.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit().putBoolean(KEY_ENABLED, v).apply();
    }

    /** 能力位三态字符串（面板 ③）。无障碍只认运行态（holder），见 capabilityLabel。 */
    public String capabilityLine() {
        return "媒体=" + (router.isMediaCapable() ? "就绪" : "未就绪")
                + " | 无障碍=" + RemoteCapability.capabilityLabel(isA11yEnabled(), RemoteCapability.isA11yReady())
                + " | 连接=" + (router.isConnected() ? "已连" : "未连");
    }

    /**
     * 注入一个事件（面板 ①）。本地伪造帧 → 路由层分派 → 若投递则调 Android 桥。
     * 与真实链路共用 router 的同一条分派/投递代码，不改真实连接基线。
     */
    public String inject(int event) {
        String out = router.inject(event, System.currentTimeMillis());
        refresh();
        return out;
    }

    /** 最近 N 条日志（面板 ②）。 */
    public String recentLogs() {
        java.util.List<String> logs = router.getLogs();
        if (logs.isEmpty()) return "（暂无日志）";
        StringBuilder sb = new StringBuilder();
        for (String s : logs) sb.append(s).append('\n');
        return sb.toString();
    }

    /** 清空日志（面板 ④）。 */
    public void clearLogs() { router.clearLogs(); refresh(); }

    /** 打开设置页内的调试面板；打开即订阅，关闭即注销。 */
    public void show() {
        // 43 批发布收口：show() 重入守卫。切态/连点会在同一帧内两次调 show()，
        // 旧实现每次都 new Dialog + addListener —— 面板叠两层、订阅泄漏两份。
        // 已在显示就只刷新，不再重建对话框与订阅（ subscription 与 dialog 一一对应）。
        if (dialog != null && dialog.isShowing()) {
            refresh();
            return;
        }
        LinearLayout root = new LinearLayout(ctx);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(16);
        root.setPadding(pad, pad, pad, pad);

        capsView = new TextView(ctx);
        capsView.setTextSize(14);
        capsView.setPadding(0, 0, 0, dp(8));
        root.addView(capsView);

        // 000-44：引导行——由「声明态 + 运行态」组合决定文案（唯一使用声明态处）。
        guideView = new TextView(ctx);
        guideView.setTextSize(12);
        guideView.setPadding(0, 0, 0, dp(8));
        root.addView(guideView);

        TextView hint = new TextView(ctx);
        hint.setTextSize(12);
        hint.setText("遥控功能默认关闭。开启仅在本地验通路；"
                + "无障碍手势需你在 系统设置→无障碍 中手动开启本服务，本面板不主动弹授权框。"
                + "\n翻页跨度 A/B/C=0.4/0.5/0.6 屏高，默认 A（最保守）：卡片/图文流用 A，"
                + "纯文字长页可用 B/C；翻不够可补按，翻过头会漏内容。档位重启后保留。");
        hint.setPadding(0, 0, 0, dp(8));
        root.addView(hint);

        // 000-44 第 2 项：无障碍排查入口（跳系统设置；不硬检测受限设置）。
        final Button diag = new Button(ctx);
        diag.setText("无障碍排查（打开系统设置）");
        diag.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { openAccessibilitySettings(); }
        });
        root.addView(diag);

        // 38 批：这个按钮一直是空的（只 addView、从不 setText）——它就是遥控总开关。
        // 开关必须自己带状态：静态「遥控」等于没修，用户仍不知道当前开没开。
        final Button toggle = new Button(ctx);
        toggleView = toggle;
        toggle.setText(toggleLabel());
        root.addView(toggle);

        // 48-R3：翻页跨度切档（A/B/C）。真机不重编译就能切，一次编译验三档。
        final Button span = new Button(ctx);
        spanView = span;
        span.setText(spanLabel());
        span.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                int next = (com.cere.readpico.wallpaper.RemoteSwipeGeometry.spanIndex() + 1) % 3;
                com.cere.readpico.wallpaper.RemoteSwipeGeometry.setSpanIndex(next);
                // 48-R4：持久化，冷启动恢复同档。
                ctx.getSharedPreferences(
                        com.cere.readpico.wallpaper.RemoteSwipeGeometry.PREF_NAME,
                        Context.MODE_PRIVATE).edit()
                        .putInt(com.cere.readpico.wallpaper.RemoteSwipeGeometry.PREF_SPAN_KEY, next)
                        .apply();
                refresh();
                Toast.makeText(ctx, "翻页跨度切到 " + spanLabel(), Toast.LENGTH_SHORT).show();
            }
        });
        root.addView(span);

        // ① 注入假事件：九种事件按钮，三列排布。
        TextView injTitle = new TextView(ctx);
        injTitle.setText("注入假事件：");
        injTitle.setTextSize(13);
        root.addView(injTitle);
        int[] events = {
                RemoteEventProto.EV_PLAY, RemoteEventProto.EV_PAUSE, RemoteEventProto.EV_PREV,
                RemoteEventProto.EV_NEXT, RemoteEventProto.EV_VOL_UP, RemoteEventProto.EV_VOL_DOWN,
                RemoteEventProto.EV_PAGE, RemoteEventProto.EV_BACK, RemoteEventProto.EV_HOME
        };
        LinearLayout grid = null;
        for (int i = 0; i < events.length; i++) {
            if (i % 3 == 0) {
                grid = new LinearLayout(ctx);
                grid.setOrientation(LinearLayout.HORIZONTAL);
                root.addView(grid);
            }
            final int ev = events[i];
            Button b = new Button(ctx);
            b.setText(RemoteEventProto.eventName(ev));
            b.setTextSize(11);
            b.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) {
                    String out = inject(ev);
                    Toast.makeText(ctx, out, Toast.LENGTH_SHORT).show();
                }
            });
            grid.addView(b, new LinearLayout.LayoutParams(0,
                    LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        }

        // ② 日志 + ③ 能力位（实时刷新）
        logView = new TextView(ctx);
        logView.setTextSize(12);
        ScrollView sv = new ScrollView(ctx);
        sv.addView(logView);
        root.addView(sv, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(220)));

        // 000-44 第 3/4 项：底部固定说明行——计数口径 + LOGONLY 语义（不再逐条塞进日志）。
        TextView countNote = new TextView(ctx);
        countNote.setTextSize(11);
        countNote.setText("投递=N 只计实际下发；LOGONLY 不计入，逐条显示在下方日志。\n"
                + "LOGONLY 语义：只记日志，不弹窗阻断，不影响媒体通道。");
        countNote.setPadding(0, dp(4), 0, dp(4));
        root.addView(countNote);

        final Button clear = new Button(ctx);
        clear.setText("清空日志");
        clear.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { clearLogs(); }
        });
        root.addView(clear);

        toggle.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                boolean next = !isEnabled();
                setEnabled(next);
                if (next && !RemoteCapability.isA11yReady()) {
                    Toast.makeText(ctx, "已开启遥控（本地验通路）。无障碍服务未绑定：手势只记日志，媒体照常。",
                            Toast.LENGTH_LONG).show();
                }
                refresh();
            }
        });

        // 订阅显示：只刷新视图，不参与分派。面板关闭后路由照常工作。
        subscription = new RemoteEventRouter.Listener() {
            @Override public void onRemoteEvent(RemoteEventProto.Event e,
                                                com.cere.readpico.wallpaper.RemoteDispatcher.Result r) {
                uiHandler.post(new Runnable() { @Override public void run() { refresh(); } });
            }
        };
        router.addListener(subscription);

        // holder 空→非空（服务被系统绑定）的瞬间刷新面板，避免「勾了但面板不更新」。
        RemoteGestureHolder.setListener(new Runnable() {
            @Override public void run() {
                uiHandler.post(new Runnable() { @Override public void run() { refresh(); } });
            }
        });
        refresh();

        dialog = new AlertDialog.Builder(ctx)
                .setTitle("遥控自测面板（.32 半件）")
                .setView(root)
                .setPositiveButton(android.R.string.ok, new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int w) { d.dismiss(); }
                })
                .create();
        dialog.setOnDismissListener(new DialogInterface.OnDismissListener() {
            @Override public void onDismiss(DialogInterface d) {
                // 成对注销：面板销毁后不得再持有视图，也不影响路由分派（30d）。
                if (subscription != null) router.removeListener(subscription);
                subscription = null;
                RemoteGestureHolder.setListener(null);
            }
        });
        dialog.show();
        refresh();
    }

    /** 开关按钮文案：功能 + 当前状态，一处生成，初始与刷新共用。 */
    private String toggleLabel() {
        return "遥控：" + (isEnabled() ? "开" : "关");
    }

    /** 48-R3：翻页跨度切档按钮文案：档名 + 当前屏高比例。 */
    private String spanLabel() {
        return "翻页跨度：" + com.cere.readpico.wallpaper.RemoteSwipeGeometry.spanLabel()
                + "（" + com.cere.readpico.wallpaper.RemoteSwipeGeometry.spanRatio() + "h）";
    }

    private void refresh() {
        if (toggleView != null) toggleView.setText(toggleLabel());
        if (spanView != null) spanView.setText(spanLabel());
        if (capsView != null) {
            capsView.setText("能力位：" + capabilityLine()
                    + "\n开关：" + (isEnabled() ? "开" : "关（默认）")
                    + " | 投递=" + router.getCountDelivered()
                    + " 日志态=" + router.getCountLogOnly()
                    + " 未知=" + router.getCountUnknown());
        }
        if (guideView != null) {
            guideView.setText("无障碍：" + RemoteCapability.guide(
                    isA11yEnabled(), RemoteCapability.isA11yReady()));
        }
        if (logView != null) logView.setText(recentLogs());
    }

    private int dp(int v) {
        return Math.round(v * ctx.getResources().getDisplayMetrics().density);
    }

    private android.os.Handler uiHandler = new android.os.Handler(android.os.Looper.getMainLooper());

    /**
     * 兼容壳（34 批续）：运行态真源已搬到独立的 RemoteGestureHolder，面板不再持有服务实例。
     * 保留本嵌套类的**唯一原因**是 dex 类定义「消失 0 类」这条判据——外部若还有旧引用
     * （旧版面板/调试代码）也不会断。新代码一律用 RemoteGestureHolder。
     */
    @Deprecated
    public static final class RemoteGestureServiceHolder {
        private RemoteGestureServiceHolder() { }
        public static void set(RemoteGestureService s) { RemoteGestureHolder.set(s); }
        public static RemoteGestureService get() { return RemoteGestureHolder.get(); }
        public static boolean isReady() { return RemoteGestureHolder.isReady(); }
        public static void clear() { RemoteGestureHolder.clear(); }
        public static void setListener(Runnable r) { RemoteGestureHolder.setListener(r); }
    }
}
