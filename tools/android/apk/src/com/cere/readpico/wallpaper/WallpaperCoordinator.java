package com.cere.readpico.wallpaper;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;

import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Calendar;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/**
 * 32批：壁纸功能的胶水协调器（新包内，MainActivity 只加少量入口级调用）。
 *
 * 职责：把「0x18 能力帧 → 判定今日该推 → 后台聚合数据 → Canvas 渲染 →
 * 分帧推送 → ACK 置位 / 失败分类」串成一条链。所有 BLE 细节通过 Bridge 注入，
 * 所有 UI 通过 Sink 回调，本类不持有 Activity/ Gatt 强引用。
 */
public final class WallpaperCoordinator {

    /** BLE 桥：MainActivity 实现，提供当前连接写原语与状态。 */
    public interface Bridge extends WallpaperPush.Transport {
        /** 设备上报的目标 MAC（用于按 MAC+date 记账）。 */
        String currentMac();
        /** 是否已连接且可写（复用 isConnected）。 */
        boolean ready();
    }

    /** UI 汇：MainActivity 实现，用于日志/显隐/权限引导。 */
    public interface Sink {
        void log(String s);
        /** gate 变化：是否显示壁纸入口按钮、是否 suspected 提示。 */
        void onGate(boolean support, boolean suspected);
        /** 需要日历/定位权限时回调，由 Activity 弹运行时权限。 */
        void onNeedPermissions();
    }

    private final Context ctx;
    private final WallpaperPush push;
    private final Sink sink;
    private final Handler main = new Handler(Looper.getMainLooper());
    private volatile Bridge bridge;
    private volatile boolean running = false;

    /* ---- 000-39A-3：16 级实验开关 + 唯一规格解析点 ---- */
    /** SharedPreferences 文件名与开关键：wallpaper/render_spec_16，boolean，缺省 false。 */
    public static final String SP_NAME = "wallpaper";
    public static final String KEY_RENDER_SPEC_16 = "render_spec_16";
    /** §九 回改第1项：最近一次 onCaps 的设备名，仅供 P9 离线预览解析规格；绝不参与 gate 判断。 */
    public static final String KEY_LAST_DEVICE = "last_device";
    /** 会话级决策锁：一次出图流程只解析一次，P9 与推送共用同一 decision 引用。 */
    private final RenderDecisionResolver specResolver = new RenderDecisionResolver();
    /** 当前设备名（onCaps 落定），供 P9 与推送按同一设备解析规格。 */
    private volatile String curDeviceName = "";

    public WallpaperCoordinator(Context ctx, Sink sink) {
        this.ctx = ctx.getApplicationContext();
        this.sink = sink;
        this.push = new WallpaperPush(this.ctx);
    }

    public void setBridge(Bridge b) {
        this.bridge = b;
        this.push.setTransport(b);
    }

    public WallpaperPush getPush() { return push; }

    /**
     * 000-39A-3 §一.1：唯一的开关读取 + 规格解析点。
     * 全工程只有本方法调 getBoolean(KEY_RENDER_SPEC_16)。会话内经 resolver 锁定同一 decision，
     * 中途改开关不影响本次；会话结束 clear() 后下次重新解析（回退即时生效）。
     *
     * §九 回改第1项（方案 B）：设备名 = 活跃会话名优先，无活跃会话时用持久化的 last_device。
     * P9 离线出图（未连接）时不再落 DEFAULT 规格（00/55/AA/FF+ORDERED），而是按"上次那台设备"
     * 解析——预览与推送同值表/同抖动，§六第4步 P9 对拍才成立。last_device 只进规格解析，
     * 绝不参与 supportWallpaperPush 的 gate 判断。
     */
    private RenderDecision decision() {
        SharedPreferences sp = ctx.getSharedPreferences(SP_NAME, Context.MODE_PRIVATE);
        boolean spec16 = sp.getBoolean(KEY_RENDER_SPEC_16, false);
        String lastDevice = sp.getString(KEY_LAST_DEVICE, "");
        String deviceName = RenderPolicy.chooseDeviceName(curDeviceName, lastDevice);
        return specResolver.resolve(deviceName, spec16);
    }

    /** 开关变化（设置页保存）时调用：清会话决策锁，使下一次出图立即按新开关取值。 */
    public void invalidateSpec() { specResolver.clear(); }

    /** 当前会话是否已锁定规格决策（供诊断/断言）。 */
    public boolean isSpecResolved() { return specResolver.isResolved(); }

    /**
     * P9：离线出图（不连蓝牙）。与推送走同一份 collect→toInput→render 单一入口，
     * 保证预览图与推送图逐字节一致（同数据、同分辨率、同深度）。同步含网络，须后台调用。
     * @return 8-bit 灰度 PNG 字节；失败返回 null。
     */
    public byte[] renderPreview(int width, int height, boolean dither1bit) {
        // 000-39A-7：原三参签名保留，委托给四参重载并传 forcedSpec=null（走既有旧路）。
        // 未连接 / pico / 未知 / 16级开关各分支逐字节与 ver47 相同（27a/27d 硬门禁）。
        return renderPreview(width, height, dither1bit, null);
    }

    /**
     * 000-39A-7：P9 按设备分派渲染。
     * @param forcedSpec 非 null（横版 PALETTE = RenderSpec.EEGO）时直接走 render(spec)；
     *                   null 走既有 useSpecPath(d) 旧路——回退分支零变化。
     */
    public byte[] renderPreview(int width, int height, boolean dither1bit, RenderSpec forcedSpec) {
        if (width <= 0 || height <= 0) return null;
        final long tsEnter = System.currentTimeMillis();
        // §九 回改第2项：出图流程入口解析一次 decision，局部变量贯穿本流程。
        // 流程中途即使设置页触发 invalidateSpec，本次 d 不变（下一流程入口才重新解析）。
        final RenderDecision d = decision();
        int verCode = dev.readpico.push.UpdateChecker.CURRENT_VERSION_CODE;
        // .26：P9 离线出图与推送走同一份诊断入口——断网、不连设备点 P9 也打完整 D1 五段。
        WallpaperData.Result data = collectWithDiag();
        final long tsCollected = System.currentTimeMillis();
        if (data == null || data.error != null) return null;
        WallpaperRenderer.Input in = toInput(data);
        // .28 令五：P9 也补 D2 RES depth 行（P9 固定 16 灰阶直出，report=out=目标尺寸）。
        postLog(WallpaperDiag.res(width, height, width, height, 16));
        // 000-39A-7：forcedSpec 优先（横版 PALETTE）；否则沿用 useSpecPath(d) 旧路。
        byte[] png;
        if (forcedSpec != null) {
            png = WallpaperRenderer.render(in, width, height, forcedSpec);
        } else {
            png = RenderPolicy.useSpecPath(d)
                    ? WallpaperRenderer.render(in, width, height, d.spec)   // 开关开：16 级
                    : WallpaperRenderer.render(in, width, height, dither1bit); // 开关关/离线：原路径 4 值
        }
        if (png == null || png.length == 0) return null;
        // 000-39A-3 §二.3：出图日志 source 三态 + bytes=最终 PNG 长度。
        postLog(d.logLine(png.length));
        final long tsRendered = System.currentTimeMillis();
        final String fp = PushDedup.sha8(png);
        final long tsEncoded = System.currentTimeMillis();
        // .27 优先①：P9 补齐 ENCODED + D4 两行，与推送同格式同指纹口径。
        // 判定标准：点 P9 后日志区出现 ENCODED ... pngSha8= 且与推送 sha8 可对拍。
        postLog(WallpaperPush.diag("ENCODED", tsEncoded, png.length, verCode, fp));
        postLog(WallpaperDiag.order(tsEnter, tsCollected, tsRendered, tsEncoded));
        return png;
    }

    /** 连接后收到 0x18：解析能力、刷新 gate。 */
    public void onCaps(String deviceName, byte[] capsFrame) {
        push.onCaps(deviceName, capsFrame);
        // §九 回改第1项：实时设备名持久化到 last_device（仅供 P9 离线规格解析，绝不参与 gate）。
        // §九 回改第2项：新会话入口清一次规格锁；decision() 只在出图流程入口取一次。
        curDeviceName = deviceName == null ? "" : deviceName;
        ctx.getSharedPreferences(SP_NAME, Context.MODE_PRIVATE).edit()
                .putString(KEY_LAST_DEVICE, curDeviceName).apply();
        specResolver.clear();
        boolean support = push.isSupportWallpaperPush();
        String mac = bridge != null ? bridge.currentMac() : "";
        boolean suspected = mac != null && !mac.isEmpty()
                && push.getCapability(mac) != null
                && DeviceCapMemory.shouldWarn(push.getCapability(mac));
        if (sink != null) sink.onGate(support && DeviceCapMemory.showEntry(push.getCapability(mac)), suspected);
    }

    /** 断连：清能力态，按钮隐藏（下次重连重新探测）。 */
    public void onDisconnected() {
        // 000-39A-3：会话结束——清规格决策锁，下次连接/出图按当前开关重新解析（回退即时生效）。
        specResolver.clear();
        curDeviceName = "";
        // §九 回改第1项：last_device 是持久化值，特意不清——P9 离线预览要按"上次那台设备"解析。
        if (sink != null) sink.onGate(false, false);
    }

    /**
     * 自动推送入口：在 0x18 就绪后调用。内部判「今天该不该推」，是则后台执行。
     * apkVer/fwVer 传当前版本串，版本变化会让能力记忆自动回退 unknown。
     * P2：forceRegen 由调用方注入（测试/调试入口），发布构建须置 false。
     */
    public void maybeAutoPush(String apkVer) {
        maybeAutoPush(apkVer, false);
    }

    public void maybeAutoPush(String apkVer, final boolean forceRegen) {
        Bridge b = bridge;
        if (b == null || !b.ready() || !push.isSupportWallpaperPush()) return;
        final String mac = b.currentMac() == null ? "" : b.currentMac();
        final String date = today();
        if (mac.isEmpty()) return;
        synchronized (this) {
            if (running) return;
            running = true;
        }
        if (!push.shouldAutoPush(mac, date, apkVer, "")) {
            synchronized (this) { running = false; }
            return;
        }
        doPushAsync(mac, date, apkVer, forceRegen);
    }

    /** 手动推送（按钮点击）：force=true 跳过全部去重，但仍受能力 gate。 */
    public void manualPush(String apkVer) {
        Bridge b = bridge;
        if (b == null || !b.ready() || !push.isSupportWallpaperPush()) return;
        final String mac = b.currentMac() == null ? "" : b.currentMac();
        if (mac.isEmpty()) return;
        synchronized (this) {
            if (running) return;
            running = true;
        }
        doPushAsync(mac, today(), apkVer, true); // P2：手动推送即 force 重生成
    }

    private void doPushAsync(final String mac, final String date, final String apkVer,
                             final boolean forceRegen) {
        new Thread(new Runnable() {
            @Override
            public void run() {
                final long tsEnter = System.currentTimeMillis();
                int verCode = dev.readpico.push.UpdateChecker.CURRENT_VERSION_CODE;
                // §九 回改第2项：推送流程入口解析一次 decision，局部变量贯穿本流程。
                // 与 P9 经 resolver 会话锁取同一决策；流程中途 invalidateSpec 不影响本次。
                final RenderDecision d = decision();
                try {
                    // P3 诊断①：生成入口
                    postLog(WallpaperPush.diag("ENTER", tsEnter, 0, verCode, ""));
                    // 1) 聚合日历/天气/定位（同步含网络，后台线程）
                    // .26：与 P9 共用 collectWithDiag()，D1 五段只此一处，杜绝两路径分叉。
                    final WallpaperData.Result data = collectWithDiag();
                    final long tsCollected = System.currentTimeMillis();
                    if (data == null || data.error != null) {
                        postLog("壁纸数据聚合失败：" + (data == null ? "null" : data.error));
                        release();
                        return;
                    }
                    // 2) 按设备上报分辨率渲染 PNG（.22：竖屏归一化，修 1216×684 横图白屏）
                    // 000-39A-7：尺寸改走三层 resolveExtentFor——上报优先(pico 零变化)，
                    // 无上报且 eego-(5B CAPS) → 768×552 横版，否则 684×1216 回退。
                    int repW = push.getDevWidth(), repH = push.getDevHeight();
                    String devName = RenderPolicy.activeDeviceName(curDeviceName,
                            ctx.getSharedPreferences(SP_NAME, Context.MODE_PRIVATE)
                                    .getString(KEY_LAST_DEVICE, ""));
                    int[] extent = RenderPolicy.resolveExtentFor(devName, repW, repH);
                    int w = extent[0], h = extent[1];
                    // D2 RES：转置 + depth 一眼可见（.28：depth 是对拍 sha8 的判据）
                    postLog(WallpaperDiag.res(repW, repH, w, h, push.getDevDepth()));
                    WallpaperRenderer.Input in = toInput(data);
                    // 000-39A-7：横版(768×552)强制 PALETTE EEGO；否则沿用既有 useSpecPath/旧路。
                    // eego 的 resolve() 是 use16=false，故必须按尺寸显式选 spec，不能靠 useSpecPath。
                    RenderSpec forced = RenderPolicy.renderSpecFor(w, h);
                    byte[] png;
                    if (forced != null) {
                        png = WallpaperRenderer.render(in, w, h, forced); // EEGO 横版 PALETTE
                    } else {
                        // §九 回改第2项：渲染用流程入口已取到的局部变量 d，不在渲染点二次调用 decision()。
                        png = RenderPolicy.useSpecPath(d)
                                ? WallpaperRenderer.render(in, w, h, d.spec)         // 开关开：16 级
                                // 39A-5 第1项：<=1 改 ==1（判据下沉 WallpaperDiag.dither1bit）。
                                // 未声明 depth=-1（及 0）不误入抖动；EEGO 不靠名字特判，靠 depth 事实。
                                : WallpaperRenderer.render(in, w, h,
                                        WallpaperDiag.dither1bit(push.getDevDepth())); // 开关关：原路径
                    }
                    if (png == null || png.length == 0) {
                        postLog("壁纸渲染失败");
                        release();
                        return;
                    }
                    // 000-39A-3 §二.3：出图日志 source 三态 + bytes=最终 PNG 长度。
                    postLog(d.logLine(png.length));
                    final long tsRendered = System.currentTimeMillis();
                    final String fp = PushDedup.sha8(png);
                    final long tsEncoded = System.currentTimeMillis();
                    // P3 诊断②：编码完成（bytes/sha8 每次重编码都会变，可独立证明是否真重新编码）
                    postLog(WallpaperPush.diag("ENCODED", tsEncoded, png.length, verCode, fp));
                    // D4：调用顺序时间戳（enter→collect→render→encoded 相对毫秒）
                    postLog(WallpaperDiag.order(tsEnter, tsCollected, tsRendered, tsEncoded));
                    // P1+P2：三元组去重判定（渲染后、拿到 PNG 指纹才可判）。force 跳过全部去重。
                    if (!push.shouldRegenerate(mac, date, verCode, fp, forceRegen)) {
                        postLog("三元组去重命中：日期|版本|内容均未变，跳过推送");
                        release();
                        return;
                    }
                    // 3) session_id + MAC/date 上下文，走既有分帧通道推送
                    byte[] sid = new byte[4];
                    int id = (int) (System.currentTimeMillis() & 0xFFFFFFFFL);
                    sid[0] = (byte) id; sid[1] = (byte) (id >>> 8);
                    sid[2] = (byte) (id >>> 16); sid[3] = (byte) (id >>> 24);
                    // P3 诊断③：推送出口（.30：追加 proto=W1 帧版本，EEGO 侧首帧校验对应字段）
                    postLog(WallpaperPush.diagPushOut(System.currentTimeMillis(), png.length, verCode, fp));
                    postLog("推送壁纸 PNG：" + png.length + " 字节 / " + w + "×" + h);
                    push.push(png, sid, mac, date, apkVer, "", new WallpaperPush.Callback() {
                        @Override public void onSuccess() {
                            postLog("壁纸推送成功（收到 0x1E ACK）");
                            release();
                        }
                        @Override public void onFailed(DeviceCapMemory.Failure kind) {
                            postLog("壁纸推送失败分类：" + kind);
                        }
                        @Override public void onAbort() {
                            // 保持连接不断；恢复监听+探活由 MainActivity 的 Bridge 完成
                            release();
                        }
                        @Override public void onDiag(String line) {
                            // 000-39A-6：TIMEOUT / ERR code=N 诊断日志上屏，便于定位链路断与固件拒
                            postLog(line);
                        }
                    });
                } catch (Throwable t) {
                    postLog("壁纸流程异常：" + t.getMessage());
                    release();
                }
            }
        }, "wallpaper-push").start();
    }

    private void release() {
        synchronized (this) { running = false; }
    }

    /**
     * .26：collect + 完整 D1 诊断的唯一入口。推送与 P9 离线出图共用，杜绝两路径打点分叉。
     * 注入 D2/D3 日志钩子，并在聚合后打 D1 fields/perm/cal/win/short + D0。
     */
    private WallpaperData.Result collectWithDiag() {
        WallpaperData.setDiag(new WallpaperData.Diag() {
            @Override public void log(String s) { postLog(s); }
        });
        final WallpaperData.Result data = WallpaperData.collect(ctx);
        if (data != null) {
            postLog(WallpaperDiag.fields(
                    !isEmpty(data.date),
                    !isEmpty(data.city) && !"--".equals(data.city),
                    data.weather != null,
                    data.todos == null ? 0 : data.todos.size(),
                    data.todosTomorrow == null ? 0 : data.todosTomorrow.size(),
                    tomorrowLabel(data.date)));
            // .25 诊断：日历读取链四行只读快照，定位「0 条」是权限/账户/数据源哪一段。
            postLog(WallpaperDiag.perm(data.calPerm));
            postLog(WallpaperDiag.cal(data.calAccounts, data.calRows));
            postLog(WallpaperDiag.win(data.calWinBegin, data.calWinEnd));
            postLog(WallpaperDiag.shortReason(data.calShort));
            // .28 令五：D1 wx=<text>|<icon> 图标两字段并排，映射错一眼可辨。
            postLog(WallpaperDiag.wx(
                    data.weather == null ? "" : data.weather.text,
                    data.weather == null ? "" : (data.weather.rawIcon == null ? "" : data.weather.rawIcon)));
            // .29 令三：两行判责诊断，统一在 collectWithDiag 打——P9 断网走缓存也必现。
            //   D2 hourly= 平滑前原值（若原值含相邻同值，平台是数据事实；否则查插值）；
            //   D2 popHas= 逐条 has("pop") 真检测（不受 optInt 兜底恒等 12 的陷阱污染）。
            WallpaperData.Hourly h = data.weather == null ? null : data.weather.hourly;
            postLog(WallpaperDiag.hourly(h == null ? null : h.temps));
            postLog(WallpaperDiag.popHas(h == null ? 0 : h.popHas, HourlySpec.SAMPLE_COUNT));
            // .30 令一.3：降水量（毫米）口径，P9 断网同样必现。
            postLog(WallpaperDiag.precip(h == null ? 0 : h.precipHas,
                    h == null ? "-" : h.precipMax));
            postLog(WallpaperDiag.precipHas(h == null ? 0 : h.precipHas, HourlySpec.SAMPLE_COUNT));
            postLog("D0 error=" + (data.error == null ? "null" : data.error)
                    + " usedCache=" + data.usedCache
                    + " usedCityCache=" + data.usedCityCache
                    + " cityId=" + (isEmpty(data.cityId) ? "-" : "set"));
        }
        return data;
    }

    private void postLog(final String s) {
        if (sink == null) return;
        main.post(new Runnable() { @Override public void run() { sink.log(s); } });
    }

    private static WallpaperRenderer.Input toInput(WallpaperData.Result d) {
        WallpaperRenderer.Input in = new WallpaperRenderer.Input();
        in.city = d.city;
        in.date = d.date;
        in.weekday = weekdayOf(d.date);
        in.usedCache = d.usedCache;
        in.todosMore = d.todosMore;
        // .23 需求补充：明日待办真实接入（今日空时渲染层顺延显示），标题带明日日期。
        in.todosTomorrowMore = d.todosTomorrowMore;
        in.tomorrowLabel = tomorrowLabel(d.date);
        List<WallpaperRenderer.Todo> todos = new ArrayList<WallpaperRenderer.Todo>();
        if (d.todos != null) {
            for (WallpaperData.Todo t : d.todos) {
                if (t != null) todos.add(new WallpaperRenderer.Todo(t.title, t.time));
            }
        }
        in.todos = todos;
        List<WallpaperRenderer.Todo> todosTm = new ArrayList<WallpaperRenderer.Todo>();
        if (d.todosTomorrow != null) {
            for (WallpaperData.Todo t : d.todosTomorrow) {
                if (t != null) todosTm.add(new WallpaperRenderer.Todo(t.title, t.time));
            }
        }
        in.todosTomorrow = todosTm;
        // .31 O-14：昼夜判据取本地当前小时（6:00~18:00 昼，其余夜）。
        // 按当前时刻判断，不只看 code——100（晴）在夜画面同样要画月亮。
        in.hour = Calendar.getInstance(Locale.CHINA).get(Calendar.HOUR_OF_DAY);
        if (d.weather != null) {
            in.weatherText = d.weather.text;
            // .28 图标双通道：优先用和风原始 code（主通道查表），原始码缺失时渲染层按 text 兜底。
            // 绝不再传设备档位（档位 1 曾命中默认 cloudy，把「晴」画成云）。
            in.icon = d.weather.rawIcon != null && !d.weather.rawIcon.isEmpty()
                    ? d.weather.rawIcon : "";
            in.temp = String.valueOf(d.weather.temp);
            in.tempHi = String.valueOf(d.weather.tempHi);
            in.tempLo = String.valueOf(d.weather.tempLo);
            in.pop = String.valueOf(d.weather.pop);
            in.obsDate = d.weather.obsDate;
            // .27 v4：逐时曲线可选增强——有则传，无则 null（渲染层降级只画高低温+图标）
            if (d.weather.hourly != null && d.weather.hourly.count() > 0) {
                in.hourlyTemps = d.weather.hourly.temps;
                in.hourlyPops = d.weather.hourly.pops;
                in.hourlyTimes = d.weather.hourly.times;
            }
        } else {
            in.weatherText = ""; in.icon = "0"; in.temp = "--";
            in.tempHi = ""; in.tempLo = ""; in.pop = ""; in.obsDate = "";
        }
        return in;
    }

    private static String today() {
        return new SimpleDateFormat("yyyy-MM-dd", Locale.CHINA).format(new Date());
    }

    private static boolean isEmpty(String s) { return s == null || s.isEmpty(); }

    /** .23：明日标签「M-D 周X」，从今日 yyyy-MM-dd +1 天算（本地时区），失败返回空。 */
    private static String tomorrowLabel(String date) {
        if (isEmpty(date) || date.length() < 10) return "";
        try {
            int y = Integer.parseInt(date.substring(0, 4));
            int m = Integer.parseInt(date.substring(5, 7)) - 1;
            int d = Integer.parseInt(date.substring(8, 10));
            java.util.Calendar c = java.util.Calendar.getInstance();
            c.set(y, m, d);
            c.add(java.util.Calendar.DAY_OF_YEAR, 1);
            String[] wd = {"", "周日", "周一", "周二", "周三", "周四", "周五", "周六"};
            return (c.get(java.util.Calendar.MONTH) + 1) + "-" + c.get(java.util.Calendar.DAY_OF_MONTH)
                    + " " + wd[c.get(java.util.Calendar.DAY_OF_WEEK)];
        } catch (Throwable t) {
            return "";
        }
    }

    /** v3 顶带星期：从 yyyy-MM-dd 解析，失败返回空。 */
    private static String weekdayOf(String date) {
        if (isEmpty(date) || date.length() < 10) return "";
        try {
            int y = Integer.parseInt(date.substring(0, 4));
            int m = Integer.parseInt(date.substring(5, 7)) - 1;
            int d = Integer.parseInt(date.substring(8, 10));
            java.util.Calendar c = java.util.Calendar.getInstance();
            c.set(y, m, d);
            String[] wd = {"", "周日", "周一", "周二", "周三", "周四", "周五", "周六"};
            return wd[c.get(java.util.Calendar.DAY_OF_WEEK)];
        } catch (Throwable t) {
            return "";
        }
    }
}
