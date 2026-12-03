/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：000-43 批 `.32` 遥控件 —— 注入式自测面板 + 能力探测 + 开关（Android 适配）。
 *
 * 这是「半件」的唯一验证手段：固件无上行遥控事件通道，故面板本地伪造事件帧
 * （RemoteEventProto.encode）喂进真实分派器，验接收→解析→分派全通路。
 *
 * 面板四功能（开工令 §二·3）：
 *  ① 注入假事件（九种事件按钮）
 *  ② 查看最近 N 条分派日志（RemoteDispatcher.LOG_CAP）
 *  ③ 显示能力位三态（媒体 / 无障碍 / 连接）
 *  ④ 清空日志
 *
 * 开关与默认值（开工令 §二·4）：遥控默认关闭（SharedPreferences 缺省 false）。
 * 开启前显式能力探测 + 文本提示，绝不默认弹授权框——无障碍是系统级敏感权限。
 * 开启时不主动跳系统设置页申请，仅在面板内提示「需在系统设置开启无障碍服务」。
 *
 * 本类只做 Android UI 与系统 APIs 编排，业务判定全在纯逻辑层（RemoteDispatcher /
 * RemoteEventProto），已被 RemoteControlTest 覆盖。
 *
 * English: injected self-test panel for the .32 remote half-piece. The device has no
 * uplink event channel, so the panel forges frames locally to exercise the full path.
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
import com.cere.readpico.wallpaper.RemoteDispatcher;
import com.cere.readpico.wallpaper.RemoteEventProto;

public final class RemoteControlPanel {

    private static final String PREF = "remote";
    private static final String KEY_ENABLED = "enabled";

    private final Context ctx;
    private final RemoteDispatcher dispatcher;
    private final RemoteMediaBridge media;
    private AlertDialog dialog;
    private TextView capsView;
    private TextView guideView;
    private TextView logView;

    public RemoteControlPanel(Context ctx) {
        this.ctx = ctx;
        this.dispatcher = new RemoteDispatcher();
        this.media = new RemoteMediaBridge(ctx);
        // 开关默认关闭：读缺省 false，绝不因首次启动而打开/弹框。
        SharedPreferences sp = ctx.getSharedPreferences(PREF, Context.MODE_PRIVATE);
        setEnabled(sp.getBoolean(KEY_ENABLED, false));
        // 能力探测：两通道独立。媒体看 AudioManager；无障碍**运行态**由 holder/service
        // 生命周期同步进 RemoteCapability（声明态 Settings.Secure 只用于引导文案）。
        // 连接态由外部 setConnected() 按真实链路更新（面板注入时用「本地注入」态）。
        dispatcher.setMediaCapable(media.isCapable());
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
        dispatcher.setConnected(v);
        // 断连即丢 seq 基线：重连后设备若已重启（seq 从 0 起），diff>0 会把它当回退帧，
        // 基线置 -1 让会话首帧恒为新帧。不缓存、不重放任何旧事件。
        if (!v) lastSeq = -1L;
    }
    public boolean isEnabled() { return dispatcher.isEnabled(); }

    /** 开关：持久化 + 同步到分派器。开启时仅文本提示能力现状，不弹授权框、不跳设置页。 */
    public void setEnabled(boolean v) {
        dispatcher.setEnabled(v);
        ctx.getSharedPreferences(PREF, Context.MODE_PRIVATE).edit().putBoolean(KEY_ENABLED, v).apply();
    }

    /** 能力位三态字符串（面板 ③）。无障碍只认运行态（holder），见 capabilityLabel。 */
    public String capabilityLine() {
        return "媒体=" + (dispatcher.isMediaCapable() ? "就绪" : "未就绪")
                + " | 无障碍=" + RemoteCapability.capabilityLabel(isA11yEnabled(), RemoteCapability.isA11yReady())
                + " | 连接=" + (dispatcher.isConnected() ? "已连" : "未连");
    }

    /**
     * 注入一个事件（面板 ①）。本地伪造帧 → 解码 → 分派 → 若投递则调 Android 桥。
     * 注入时临时把连接态视为「本地注入」：无真机也能验通路；不改真实链路状态。
     */
    public String inject(int event) {
        byte[] frame = RemoteEventProto.encode(event, System.currentTimeMillis(), 0L, seqNext++);
        RemoteEventProto.Event parsed = RemoteEventProto.decode(frame);
        boolean prevConn = dispatcher.isConnected();
        dispatcher.setConnected(true); // 本地注入：验通路用，不代表真实 BLE 连接
        RemoteDispatcher.Result r = dispatcher.dispatch(parsed, System.currentTimeMillis());
        dispatcher.setConnected(prevConn);
        if (r.delivered) {
            if (r.channel == RemoteDispatcher.Channel.MEDIA) media.perform(r.action);
            else if (r.channel == RemoteDispatcher.Channel.GESTURE) performGesture(r.action);
        }
        refresh();
        return r.log.isEmpty() ? "（开关关闭，零处理）" : r.log;
    }

    /**
     * 真实 STATUS notify 收到遥控帧时的入口（接收侧结构预留）。
     * 前置 B 已确认固件无上行事件通道，故正常不会走到这里；一旦将来固件件补上通道，
     * 本方法是唯一接盘点：开关关闭或 magic 不符一律静默忽略，绝不抛错、不打断既有分派。
     * @return 是否消费了该帧（true=遥控帧已处理，调用方应 return 不再走既有分支）
     */
    public boolean onRemoteFrame(byte[] frame) {
        // 000-46 第 1 项：入口判据单点（与宿主断言 29a/29b/29c 同一条代码路径）。
        final int entry = RemoteEventProto.checkEntry(frame);
        if (entry == RemoteEventProto.ENTRY_NOT_REMOTE) return false;
        if (entry != RemoteEventProto.ENTRY_OK) {
            // 本帧族但违约：吞掉 + 一行日志，不抛、不断连、不影响其它 opcode。
            uiLogBridge("remote: REJECT " + RemoteEventProto.entryReason(entry)
                    + " len=" + frame.length);
            return true;
        }
        if (!isEnabled()) return true; // 开关关闭：静默吞掉遥控帧，零日志噪音
        RemoteEventProto.Event parsed = RemoteEventProto.decode(frame);
        if (parsed == null) return true; // 解析层已降级（长度/版本/magic 任一不符）
        // seq 去重（000-46 第 1 项）：32 位回绕按 diff>0 判新帧；重复/回退帧丢弃不投递。
        if (!RemoteEventProto.isNewerSeq(lastSeq, parsed.seq)) {
            uiLogBridge("remote: DROP seq=" + parsed.seq + " last=" + lastSeq + "（重复/乱序）");
            return true;
        }
        lastSeq = parsed.seq;
        setConnected(true); // notify 到达即处于连接态
        RemoteDispatcher.Result r = dispatcher.dispatch(parsed, System.currentTimeMillis());
        if (r.delivered) {
            if (r.channel == RemoteDispatcher.Channel.MEDIA) media.perform(r.action);
            else if (r.channel == RemoteDispatcher.Channel.GESTURE) performGesture(r.action);
        }
        if (!r.log.isEmpty()) uiLogBridge(r.log);
        return true;
    }

    /** 把分派日志送到 MainActivity 的 uiLog（由构造时传入回调，避免持有 Activity 强引用面）。 */
    private android.os.Handler uiHandler = new android.os.Handler(android.os.Looper.getMainLooper());
    private void uiLogBridge(final String s) {
        uiHandler.post(new Runnable() {
            @Override public void run() { android.widget.Toast.makeText(ctx, s, android.widget.Toast.LENGTH_SHORT).show(); }
        });
    }

    private long seqNext = 1;

    /** 接收侧 seq 基线（000-46）：只由 onRemoteFrame 更新；-1 = 会话基线未知（首帧/断连后）。 */
    private long lastSeq = -1L;

    private void performGesture(RemoteDispatcher.Action action) {
        // 无障碍服务由系统绑定；这里经 onBind 持有的实例派发，未开启则由分派器降级。
        RemoteGestureService svc = RemoteGestureServiceHolder.get();
        if (svc != null) svc.perform(action);
    }

    /** 最近 N 条日志（面板 ②）。 */
    public String recentLogs() {
        java.util.List<String> logs = dispatcher.getLogs();
        if (logs.isEmpty()) return "（暂无日志）";
        StringBuilder sb = new StringBuilder();
        for (String s : logs) sb.append(s).append('\n');
        return sb.toString();
    }

    /** 清空日志（面板 ④）。 */
    public void clearLogs() { dispatcher.clearLogs(); refresh(); }

    /** 打开设置页内的调试面板。 */
    public void show() {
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
                + "无障碍手势需你在 系统设置→无障碍 中手动开启本服务，本面板不主动弹授权框。");
        hint.setPadding(0, 0, 0, dp(8));
        root.addView(hint);

        // 000-44 第 2 项：无障碍排查入口（跳系统设置；不硬检测受限设置）。
        final Button diag = new Button(ctx);
        diag.setText("无障碍排查（打开系统设置）");
        diag.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { openAccessibilitySettings(); }
        });
        root.addView(diag);

        final Button toggle = new Button(ctx);
        root.addView(toggle);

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

        // holder 空→非空（服务被系统绑定）的瞬间刷新面板，避免「勾了但面板不更新」。
        RemoteGestureServiceHolder.setListener(new Runnable() {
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
            @Override public void onDismiss(DialogInterface d) { RemoteGestureServiceHolder.setListener(null); }
        });
        dialog.show();
        refresh();
    }

    private void refresh() {
        if (capsView != null) {
            capsView.setText("能力位：" + capabilityLine()
                    + "\n开关：" + (isEnabled() ? "开" : "关（默认）")
                    + " | 投递=" + dispatcher.getCountDelivered()
                    + " 日志态=" + dispatcher.getCountLogOnly()
                    + " 未知=" + dispatcher.getCountUnknown());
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

    /**
     * 系统绑定的无障碍服务实例持有者（RemoteGestureService 生命周期里登记/清零）。
     * 000-44：set()/clear() 同步把运行态写入 RemoteCapability 单一真源，并通知面板刷新；
     * 解绑(onUnbind)/销毁(onDestroy)必须 clear()，否则会出现「僵尸非空」。
     */
    public static final class RemoteGestureServiceHolder {
        private static volatile RemoteGestureService instance;
        private static volatile Runnable onChanged;

        public static void set(RemoteGestureService s) {
            instance = s;
            RemoteCapability.setA11yReady(s != null);
            notifyChanged();
        }

        public static RemoteGestureService get() { return instance; }

        public static boolean isReady() { return instance != null; }

        /** 解绑/销毁统一入口：实例清空 + 真源归零 + 通知刷新。 */
        public static void clear() { set(null); }

        /** 面板打开时登记刷新回调；对话框消失时置 null，避免持有已销毁视图。 */
        public static void setListener(Runnable r) { onChanged = r; }

        private static void notifyChanged() {
            Runnable r = onChanged;
            if (r != null) {
                try { r.run(); } catch (Throwable ignored) { }
            }
        }
    }
}
