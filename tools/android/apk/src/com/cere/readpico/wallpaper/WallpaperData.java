/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：32批 §3.7「天气/待办壁纸」的聚合入口。把三路数据源（系统日历、
 * 一次性定位 + 和风地理编码、和风天气）汇总成设备端 JSON schema v1 的 POJO，
 * 并负责序列化。设计红线——
 *   ① 任何一路数据源失败都降级，绝不抛异常崩溃：权限没有→空待办；定位失败→
 *      上次城市缓存；断网→上次天气缓存并标记 usedCache；key 为空→天气区无数据。
 *   ② 坐标原文只发给和风换 city id，**绝不写进设备 JSON**（隐私）。
 *   ③ API key 只从 SharedPreferences("wallpaper") 读，绝不硬编码、绝不进仓库。
 *
 * 本类依赖 android.jar（Context / CalendarContract / LocationManager / org.json），
 * 只能在 APK 侧编译与运行；同步网络调用，**必须在后台线程调用 collect()**。
 */
package com.cere.readpico.wallpaper;

import android.content.ContentUris;
import android.content.Context;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.location.Location;
import android.location.LocationManager;
import android.net.Uri;
import android.provider.CalendarContract;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.Charset;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Calendar;
import java.util.List;
import java.util.Locale;

public final class WallpaperData {

    private WallpaperData() {}

    private static final Charset UTF8 = Charset.forName("UTF-8");
    private static final int TIMEOUT_MS = 10000;       // 出网超时：地理编码/天气都是轻量 GET
    private static final int MAX_BODY_BYTES = 64 * 1024;
    private static final int TODO_LIMIT = 5;           // 壁纸上最多 5 条待办（TemplatePicker.todoLimit 同值）
    // CalendarContract.EventsColumns.STATUS_CANCELED 的取值（该接口是 protected，
    // 跨包无法直接引用常量名，故在此以同值常量承载，并留注释溯源）。
    private static final int EVENT_STATUS_CANCELED = 2;

    /* ---- D2/D3 诊断钩子：只加观测，不改数据/降级逻辑；默认 no-op ---- */
    /** 诊断日志汇。由 Coordinator 注入，转发到 APK 日志区；未注入时零开销。 */
    public interface Diag { void log(String s); }
    private static volatile Diag sDiag = null;
    public static void setDiag(Diag d) { sDiag = d; }
    private static void dlog(String s) {
        if (sDiag == null) return;
        try { sDiag.log(s); } catch (Throwable ignored) { /* 诊断失败绝不影响主流程 */ }
    }

    /* ---- SharedPreferences 键位：设置界面与主代理对接用（key 由用户填入）---- */
    /** 本功能独立的 SP 文件（与 AI 的 "ai" 分开）。 */
    public static final String PREF = "wallpaper";
    /** 和风天气 API key（用户填写，只存本机）。 */
    public static final String KEY_QWEATHER = "qweather_key";
    /** 代码令六 B1：和风专属 host（纯域名，如 xxx.re.qweatherapi.com）。 */
    public static final String KEY_HOST = "qweather_host";
    /** 代码令六 B2：传参方式 query / header。 */
    public static final String KEY_PARAM_MODE = "qweather_param_mode";
    /** 隐私开关：true = 待办只留条数、title 置空。 */
    public static final String KEY_PRIVACY_MASK = "privacy_mask";

    /* ---- 内部缓存键位（公开以便宿主测试/排障）---- */
    public static final String CACHE_CITY_NAME = "city_name";
    public static final String CACHE_CITY_ID = "city_id";
    public static final String CACHE_WEATHER_JSON = "weather_json";

    /* ---- 和风端点：host 由 WeatherConfig 提供，无硬编码默认 host（B1）----
     * 路径常量供日志 maskPath() 标识端点；完整 URL 由 WeatherConfig.*Url() 拼。
     * .22 修正：GEO 专属 host 路径必须带 /geo 前缀，与 WeatherConfig.PATH_GEO 同源。 */
    private static final String PATH_GEO = WeatherConfig.PATH_GEO;
    private static final String PATH_NOW = "/v7/weather/now";
    private static final String PATH_3D = "/v7/weather/3d";
    private static final String PATH_24H = "/v7/weather/24h"; // .27 v4 可选增强

    /** 三项配置 + 校验结果，由 collect() 从 SP 读取后传给各数据链。 */
    private static final class WConfig {
        final String host, key, mode, missing;
        final boolean ok;
        WConfig(String host, String key, String mode) {
            this.host = host; this.key = key; this.mode = mode;
            this.missing = WeatherConfig.validate(host, key, mode);
            this.ok = this.missing == null;
        }
    }

    /** 一条待办：title + time；全天日程 time = "全天"。 */
    public static final class Todo {
        public final String title;
        public final String time;
        public Todo(String title, String time) {
            this.title = title == null ? "" : title;
            this.time = time == null ? "" : time;
        }
    }

    /** .23 需求补充：一次日期窗口查询的结果（列表 + 超出 TODO_LIMIT 的条数）。
     *  .25 诊断：附窗口绝对毫秒与 Provider 实际返回行数（只读诊断，不参与任何分支）。 */
    private static final class TodoGroup {
        final List<Todo> list = new ArrayList<Todo>();
        int more = 0;
        long winBegin = -1L;   // 今日窗口起（ms），未查询=-1
        long winEnd = -1L;     // 今日窗口止（ms），未查询=-1
        int rows = -1;         // Provider 返回的行数（含被取消项），未查询=-1；权限拒=-2；异常=-3
    }

    /** .27 v4：12h 逐时曲线数据（可选增强；null = 降级只画高低温+图标）。 */
    public static final class Hourly {
        public final int[] temps;     // 连续 12 个整点温度（平滑前原值，D2 hourly 打的就是它）
        public final int[] pops;      // 对应整点降水概率（0..100）
        public final String[] times;  // 对应 fxTime 原串（轴标签由 HourlySpec.hourOf 提取）
        public final int popHas;      // .29：原始 JSON 真含 pop 键的点数（0..12），与缓存同行
        public final int precipHas;   // .30：原始 JSON 真含 precip 键的点数（0..12）
        public final String precipMax;// .30：降水量（毫米）最大值一位小数；"0"=无降水/"-"=无有效值
        public Hourly(int[] temps, int[] pops, String[] times) {
            this(temps, pops, times, HourlySpec.SAMPLE_COUNT, 0, "-"); // 旧路径兼容
        }
        public Hourly(int[] temps, int[] pops, String[] times, int popHas) {
            this(temps, pops, times, popHas, 0, "-");
        }
        public Hourly(int[] temps, int[] pops, String[] times, int popHas,
                      int precipHas, String precipMax) {
            this.temps = temps;
            this.pops = pops;
            this.times = times;
            this.popHas = popHas;
            this.precipHas = precipHas;
            this.precipMax = precipMax;
        }
        public int count() { return temps == null ? 0 : temps.length; }
    }

    /** 天气数据（已映射为设备端整数档位）。 */
    public static final class Weather {
        public final int icon;        // 设备档位 0..9，见 mapIcon() 注释（进设备 JSON）
        public final String rawIcon;  // .28：和风原始 icon code 字符串（如 "100"），仅供 APK 本地渲染双通道查表，不进设备 JSON
        public final String text;     // 天气文字，如「多云」
        public final int temp;        // 实况温度
        public final int tempHi;      // 今日最高
        public final int tempLo;      // 今日最低
        public final int pop;         // 降水概率（百分数整数）
        public final String obsDate;  // 观测日期 yyyy-MM-dd（缓存回退时由渲染层标注）
        public final Hourly hourly;   // .27 v4：12h 曲线数据，null=可选增强失败降级
        public Weather(int icon, String text, int temp, int tempHi, int tempLo,
                       int pop, String obsDate) {
            this(icon, "", text, temp, tempHi, tempLo, pop, obsDate, null);
        }
        public Weather(int icon, String text, int temp, int tempHi, int tempLo,
                       int pop, String obsDate, Hourly hourly) {
            this(icon, "", text, temp, tempHi, tempLo, pop, obsDate, hourly);
        }
        /** .28：带原始 code 的完整构造。rawIcon 允许空（降级时靠 text 兜底）。 */
        public Weather(int icon, String rawIcon, String text, int temp, int tempHi, int tempLo,
                       int pop, String obsDate, Hourly hourly) {
            this.icon = icon;
            this.rawIcon = rawIcon == null ? "" : rawIcon;
            this.text = text == null ? "" : text;
            this.temp = temp;
            this.tempHi = tempHi;
            this.tempLo = tempLo;
            this.pop = pop;
            this.obsDate = obsDate == null ? "" : obsDate;
            this.hourly = hourly;
        }
    }

    /** 定位反查得到的城市。 */
    private static final class City {
        final String name;
        final String id;
        City(String name, String id) { this.name = name; this.id = id; }
    }

    /**
     * 聚合结果。字段均为 public 便于主代理直接读；json 为最终序列化串。
     * error 仅在 Context 为空这类无法继续的情况下非 null——各路数据源失败
     * 走降级，不往 error 里塞，避免调用方误判为整次失败。
     */
    public static final class Result {
        public String error = null;
        public String date = "";                // 本地日期 yyyy-MM-dd
        public String city = "--";              // 城市名；从未有数据时为 "--"
        public String cityId = "";              // 和风 city id（对接/排障用，不进 JSON）
        public Weather weather = null;          // null = 天气区无数据
        public List<Todo> todos = new ArrayList<Todo>();     // 今日待办
        public List<Todo> todosTomorrow = new ArrayList<Todo>(); // .23 需求补充：明日待办（今日空时顺延显示）
        public int todosMore = 0;               // 今日超过 5 条的条数
        public int todosTomorrowMore = 0;       // .23 明日超过 5 条的条数
        /* ---- .25 诊断：日历读取链只读快照（不进 JSON、不参与任何分支）---- */
        public boolean calPerm = false;         // READ_CALENDAR 是否授予
        public int calAccounts = -1;            // 已注册日历账户数；查询失败=-1
        public long calWinBegin = -1L;          // 今日窗口起 ms
        public long calWinEnd = -1L;            // 今日窗口止 ms
        public int calRows = -1;                // 今日窗口 Provider 返回行数；权限拒=-2/异常=-3
        public String calShort = "";            // 短路原因：perm_denied / no_account / provider_ex / config_missing / none
        public String obsDate = "";             // 观测日期（weather 为空时为空串）
        public boolean usedCache = false;       // 天气是否来自上次缓存
        public boolean usedCityCache = false;   // 城市是否来自上次缓存
        public String json = "";                // 最终 JSON（toJson() 的结果）

        /**
         * 按设备端 schema v1 序列化。为让设备解析器字段稳定，weather 恒为对象：
         * 无数据时全部字段写默认值（icon=0、text=""、obs_date=""），
         * 渲染层以「icon==0 且 text 为空」判定天气区无数据。
         */
        public String toJson() {
            try {
                JSONObject root = new JSONObject();
                root.put("schema", 1);
                root.put("date", date == null ? "" : date);
                root.put("city", city == null ? "--" : city);

                JSONObject w = new JSONObject();
                if (weather != null) {
                    w.put("icon", weather.icon);
                    w.put("text", weather.text);
                    w.put("temp", weather.temp);
                    w.put("temp_hi", weather.tempHi);
                    w.put("temp_lo", weather.tempLo);
                    w.put("pop", weather.pop);
                    w.put("obs_date", weather.obsDate);
                } else {
                    w.put("icon", 0);
                    w.put("text", "");
                    w.put("temp", 0);
                    w.put("temp_hi", 0);
                    w.put("temp_lo", 0);
                    w.put("pop", 0);
                    w.put("obs_date", "");
                }
                root.put("weather", w);

                JSONArray arr = new JSONArray();
                for (Todo t : todos) {
                    if (t == null) continue;
                    JSONObject item = new JSONObject();
                    item.put("title", t.title);
                    item.put("time", t.time);
                    arr.put(item);
                }
                root.put("todos", arr);
                root.put("todos_more", todosMore);
                // .23 需求补充：明日待办随今日一并序列化（今日空时渲染层顺延取用）。
                JSONArray arrTm = new JSONArray();
                if (todosTomorrow != null) {
                    for (Todo t : todosTomorrow) {
                        if (t == null) continue;
                        JSONObject item = new JSONObject();
                        item.put("title", t.title);
                        item.put("time", t.time);
                        arrTm.put(item);
                    }
                }
                root.put("todos_tomorrow", arrTm);
                root.put("todos_tomorrow_more", todosTomorrowMore);
                return root.toString();
            } catch (JSONException e) {
                // org.json 理论上不会因基本类型抛错；真发生了给一个合法的最小骨架。
                return "{\"schema\":1,\"date\":\"\",\"city\":\"--\","
                        + "\"weather\":{\"icon\":0,\"text\":\"\",\"temp\":0,\"temp_hi\":0,"
                        + "\"temp_lo\":0,\"pop\":0,\"obs_date\":\"\"},"
                        + "\"todos\":[],\"todos_more\":0}";
            }
        }
    }

    /**
     * 聚合入口。同步执行（含网络），**必须在后台线程调用**。
     * 任何一路失败都降级，不抛异常。
     */
    public static Result collect(Context ctx) {
        Result r = new Result();
        if (ctx == null) {
            r.error = "Context 为空";
            r.json = r.toJson();
            return r;
        }

        try {
            Calendar now = Calendar.getInstance(); // 本地时区
            r.date = dateOf(now);

            // 一、日历待办（.23 需求补充：今日 + 明日各查一次，今日空时渲染层顺延到明日）
            // 权限缺失 / 无事件 → 空列表，壁纸上显示「暂无待办事项」。
            // .25 诊断：仅采集只读快照，不参与任何分支判断（权限/账户/窗口/行数/短路原因）。
            r.calPerm = ctx.checkSelfPermission(android.Manifest.permission.READ_CALENDAR)
                    == PackageManager.PERMISSION_GRANTED;
            r.calAccounts = countCalendarAccounts(ctx); // 失败 -1
            TodoGroup today = queryTodos(ctx, 0);
            r.todos = today.list;
            r.todosMore = today.more;
            r.calWinBegin = today.winBegin;
            r.calWinEnd = today.winEnd;
            r.calRows = today.rows;
            r.calShort = shortReason(r.calPerm, r.calAccounts, today.rows);
            TodoGroup tomorrow = queryTodos(ctx, 1);
            r.todosTomorrow = tomorrow.list;
            r.todosTomorrowMore = tomorrow.more;

            // B1：读三项配置（host + key + 传参方式），缺一即壁纸功能级降级。
            // 配置缺失属「用户未配置」，不写 r.error（避免 Coordinator 误记为设备能力失败），
            // 只走缓存或空值降级，待办照常；B4 故障态由渲染层显示。
            String key = str(sp(ctx).getString(KEY_QWEATHER, ""));
            String host = str(sp(ctx).getString(KEY_HOST, ""));
            String mode = str(sp(ctx).getString(KEY_PARAM_MODE, ""));
            WConfig wc = new WConfig(host, key, mode);
            if (!wc.ok) {
                dlog("B1 壁纸功能降级：配置缺项=" + wc.missing
                        + "（" + WeatherConfig.HOST_GUIDE + "）");
            }

            // 二、定位城市：配置合法才查网；否则读缓存；从未缓存 → "--"
            if (wc.ok) {
                City city = resolveCity(ctx, wc);
                if (city != null) {
                    saveCity(ctx, city);
                    r.city = city.name;
                    r.cityId = city.id;
                }
            }
            // .30 纯日程档：配置缺失时连城市缓存也不读，显示 "--"（渲染层转「城市获取失败」），
            // 避免拿旧定位给「无配置」状态涂脂抹粉。配置完整才回退城市缓存。
            if ("--".equals(r.city) && wc.ok) {
                City cached = loadCity(ctx);
                if (cached != null) {
                    r.city = cached.name;
                    r.cityId = cached.id;
                    r.usedCityCache = true;
                } else {
                    r.city = "--";
                }
            }

            // 三、天气：配置合法且有 city id 才查网，失败读缓存并标记 usedCache。
            if (wc.ok && r.cityId != null && r.cityId.length() > 0) {
                Weather fresh = fetchWeather(r.cityId, wc, r.date);
                if (fresh != null) {
                    r.weather = fresh;
                    r.obsDate = fresh.obsDate;
                    saveWeather(ctx, fresh);
                }
            }
            // .30 纯日程档：配置缺失时绝不读天气缓存——天气区必须显示「天气获取失败」，
            // 否则会拿旧天气冒充失败态。只有配置完整时才走缓存降级（含 O-9 跨日曲线过滤）。
            if (r.weather == null && wc.ok) {
                Weather cached = loadWeather(ctx, r.date);
                if (cached != null) {
                    r.weather = cached;
                    r.obsDate = cached.obsDate;
                    r.usedCache = true;
                }
            }

            // 四、隐私脱敏：只留条数、清空 title；todos_more 照常（今日与明日同样处理）
            if (sp(ctx).getBoolean(KEY_PRIVACY_MASK, false)) {
                r.todos = maskTodos(r.todos);
                r.todosTomorrow = maskTodos(r.todosTomorrow);
            }
        } catch (Exception e) {
            // 兜底：任何未预料的异常都不许把壁纸链路打崩。已聚合到的字段保留，
            // 其余维持降级默认值；error 仅作诊断，主流程不据此判失败。
            r.error = "聚合异常：" + (e.getMessage() == null
                    ? e.getClass().getSimpleName() : e.getMessage());
        }

        r.json = r.toJson();
        return r;
    }

    /** 便捷方法：直接拿最终 JSON 串。 */
    public static String collectJson(Context ctx) {
        return collect(ctx).toJson();
    }

    private static android.content.SharedPreferences sp(Context ctx) {
        return ctx.getSharedPreferences(PREF, Context.MODE_PRIVATE);
    }

    /* ========================= 一、日历待办 ========================= */

    /**
     * .25 诊断：只读统计已注册日历账户数。任何异常返回 -1，绝不抛、绝不改主流程。
     */
    private static int countCalendarAccounts(Context ctx) {
        Cursor c = null;
        try {
            c = ctx.getContentResolver().query(
                    CalendarContract.Calendars.CONTENT_URI,
                    new String[]{ CalendarContract.Calendars._ID }, null, null, null);
            return c == null ? -1 : c.getCount();
        } catch (Throwable t) {
            return -1; // 权限拒 / Provider 不可用 / 无此表
        } finally {
            if (c != null) {
                try { c.close(); } catch (Throwable ignored) { }
            }
        }
    }

    /**
     * .25 诊断：短路原因枚举（纯函数，宿主可测）。判定顺序固定：
     * 权限拒 > 查询异常 > 账户为0 > 查到0行 > 正常。
     */
    static String shortReason(boolean perm, int accounts, int rows) {
        if (!perm) return "perm_denied";
        if (rows == -3) return "provider_ex";
        if (rows == -2) return "perm_denied";
        if (accounts == 0) return "no_account";
        if (rows > 0) return "none";
        if (rows == 0) return "empty_or_nonstandard";
        return "unknown";
    }

    /**
     * .23 需求补充：查询某一天的待办窗口。
     * @param dayOffset 0=今日、1=明日（相对本地今日 0 点）
     * @return 该窗口的待办列表与超出 TODO_LIMIT 的条数；无权限/Provider 异常返回空组。
     */
    private static TodoGroup queryTodos(Context ctx, int dayOffset) {
        TodoGroup group = new TodoGroup();
        if (ctx.checkSelfPermission(android.Manifest.permission.READ_CALENDAR)
                != PackageManager.PERMISSION_GRANTED) {
            group.rows = -2; // .25 诊断：权限拒绝短路（不是「查到0行」）
            return group; // 无权限：空列表
        }

        Calendar beginCal = Calendar.getInstance();
        beginCal.set(Calendar.HOUR_OF_DAY, 0);
        beginCal.set(Calendar.MINUTE, 0);
        beginCal.set(Calendar.SECOND, 0);
        beginCal.set(Calendar.MILLISECOND, 0);
        beginCal.add(Calendar.DAY_OF_YEAR, dayOffset); // .23：0=今日 1=明日
        long begin = beginCal.getTimeInMillis();
        Calendar endCal = (Calendar) beginCal.clone();
        endCal.add(Calendar.DAY_OF_YEAR, 1);
        long end = endCal.getTimeInMillis();
        group.winBegin = begin; // .25 诊断：窗口绝对毫秒
        group.winEnd = end;

        Uri.Builder ub = CalendarContract.Instances.CONTENT_URI.buildUpon();
        ContentUris.appendId(ub, begin);
        ContentUris.appendId(ub, end);

        String[] projection = new String[] {
                CalendarContract.Instances.TITLE,
                CalendarContract.Instances.DTSTART,
                CalendarContract.Instances.ALL_DAY,
                CalendarContract.Instances.STATUS
        };
        // CalendarContract.Instances.STATUS 与 Events.STATUS 同为 "status" 列；
        // 再在行循环里二次判一次，双保险排除已取消/已拒绝的邀约。
        String selection = "(" + CalendarContract.Instances.STATUS + " IS NULL OR "
                + CalendarContract.Instances.STATUS + " != ?)";
        String[] args = new String[] { String.valueOf(EVENT_STATUS_CANCELED) };
        String sort = CalendarContract.Instances.DTSTART + " ASC";

        Cursor cur = null;
        try {
            cur = ctx.getContentResolver().query(ub.build(), projection, selection, args, sort);
            if (cur == null) return group;
            int iTitle = cur.getColumnIndex(CalendarContract.Instances.TITLE);
            int iStart = cur.getColumnIndex(CalendarContract.Instances.DTSTART);
            int iAllDay = cur.getColumnIndex(CalendarContract.Instances.ALL_DAY);
            int iStatus = cur.getColumnIndex(CalendarContract.Instances.STATUS);

            int total = 0;
            while (cur.moveToNext()) {
                if (cursorInt(cur, iStatus, 0) == EVENT_STATUS_CANCELED) {
                    continue;
                }
                total++;
                if (group.list.size() >= TODO_LIMIT) continue; // 仍继续数 total，算 more

                boolean allDay = cursorInt(cur, iAllDay, 0) != 0;
                String title = cursorStr(cur, iTitle);
                String time = allDay ? "全天" : timeOf(cursorLong(cur, iStart, System.currentTimeMillis()));
                group.list.add(new Todo(title, time));
            }
            group.more = total > TODO_LIMIT ? total - TODO_LIMIT : 0;
            group.rows = total; // .25 诊断：Provider 实际返回行数（含取消项）
        } catch (Exception e) {
            // Provider 抛错/权限被中途撤销：按无待办降级，不把半截数据交出去。
            group.list.clear();
            group.more = 0;
            group.rows = -3; // .25 诊断：查询异常
        } finally {
            if (cur != null) {
                cur.close();
            }
        }
        return group;
    }

    /** .23：隐私脱敏——只留 time、清空 title（今日与明日共用）。 */
    private static List<Todo> maskTodos(List<Todo> src) {
        List<Todo> masked = new ArrayList<Todo>();
        if (src == null) return masked;
        for (Todo t : src) {
            masked.add(new Todo("", t == null ? "" : t.time));
        }
        return masked;
    }

    private static int cursorInt(Cursor c, int idx, int def) {
        if (idx < 0 || c.isNull(idx)) return def;
        return c.getInt(idx);
    }

    private static long cursorLong(Cursor c, int idx, long def) {
        if (idx < 0 || c.isNull(idx)) return def;
        return c.getLong(idx);
    }

    private static String cursorStr(Cursor c, int idx) {
        if (idx < 0 || c.isNull(idx)) return "";
        return c.getString(idx);
    }

    private static String timeOf(long millis) {
        return new SimpleDateFormat("HH:mm", Locale.getDefault()).format(
                new java.util.Date(millis));
    }

    private static String dateOf(Calendar c) {
        return String.format(Locale.US, "%04d-%02d-%02d",
                c.get(Calendar.YEAR), c.get(Calendar.MONTH) + 1,
                c.get(Calendar.DAY_OF_MONTH));
    }

    /* ================= 二、定位 + 和风地理编码 ================= */

    /** 只取缓存定位（GPS/NETWORK），不做持续定位；再向和风换 city name/id。 */
    private static City resolveCity(Context ctx, WConfig wc) {
        boolean fine = ctx.checkSelfPermission(android.Manifest.permission.ACCESS_FINE_LOCATION)
                == PackageManager.PERMISSION_GRANTED;
        boolean coarse = ctx.checkSelfPermission(android.Manifest.permission.ACCESS_COARSE_LOCATION)
                == PackageManager.PERMISSION_GRANTED;
        if (!fine && !coarse) return null;

        LocationManager lm = (LocationManager) ctx.getSystemService(Context.LOCATION_SERVICE);
        if (lm == null) return null;

        Location best = null;
        String bestProvider = "none";
        String[] providers = new String[] {
                LocationManager.GPS_PROVIDER, LocationManager.NETWORK_PROVIDER
        };
        for (String p : providers) {
            try {
                Location loc = lm.getLastKnownLocation(p);
                if (loc != null && (best == null || loc.getTime() > best.getTime())) {
                    best = loc;
                    bestProvider = LocationManager.GPS_PROVIDER.equals(p) ? "gps" : "network";
                }
            } catch (SecurityException ignored) {
                // 权限被撤：换下一个 provider
            } catch (Exception ignored) {
                // provider 不可用：降级
            }
        }
        // D3：定位回调读数（坐标有无 + 来源 + 精度半径；此刻城市名未反编码，打 -）
        dlog(WallpaperDiag.loc(best != null, bestProvider,
                best == null ? -1 : (int) best.getAccuracy(), null));
        if (best == null) return null;

        // 坐标只出现在发给和风的 URL 里，绝不落进设备 JSON / 日志；host/传参方式来自配置。
        String url = WeatherConfig.geoUrl(wc.host, wc.key, wc.mode,
                best.getLatitude(), best.getLongitude());
        String body = httpGet(url, WeatherConfig.headerName(wc.mode),
                WeatherConfig.headerValue(wc.key, wc.mode)); // D2：REQ/RESP 在 httpGet 内打（脱敏）
        if (body == null) {
            dlog("B5 根因口径：GEO 请求失败（具体档位见紧邻的 D2 RESP code/len）");
            return null;
        }
        try {
            JSONObject jo = new JSONObject(body);
            // B5：业务 code 按字符串比较 "200"；字段数在此补打。
            dlog(WallpaperDiag.resp(PATH_GEO, 200, body.length(), jo.length())); // D2：GEO 解析字段数
            dlog("B5 GEO 业务code=" + jo.optString("code", "") + "（按字符串比较 200）");
            if (!"200".equals(jo.optString("code", ""))) return null;
            JSONArray locs = jo.optJSONArray("location");
            if (locs == null || locs.length() == 0) return null;
            JSONObject first = locs.optJSONObject(0);
            if (first == null) return null;
            String name = first.optString("name", "");
            String id = first.optString("id", "");
            if (name.isEmpty() || id.isEmpty()) return null;
            // D3：反编码城市名落地（坐标仍不进日志）
            dlog(WallpaperDiag.loc(true, bestProvider,
                    (int) best.getAccuracy(), name));
            return new City(name, id);
        } catch (Exception e) {
            return null;
        }
    }

    private static void saveCity(Context ctx, City c) {
        sp(ctx).edit()
                .putString(CACHE_CITY_NAME, c.name)
                .putString(CACHE_CITY_ID, c.id)
                .apply();
    }

    private static City loadCity(Context ctx) {
        String name = sp(ctx).getString(CACHE_CITY_NAME, "");
        String id = sp(ctx).getString(CACHE_CITY_ID, "");
        if (name == null || id == null || name.isEmpty() || id.isEmpty()) return null;
        return new City(name, id);
    }

    /* ========================= 三、和风天气 ========================= */

    /** 用 city id 拉 now + 3d：now 给实况 temp/text/icon，3d[0] 给今日高低温/pop。 */
    private static Weather fetchWeather(String cityId, WConfig wc, String today) {
        String hName = WeatherConfig.headerName(wc.mode);
        String hVal = WeatherConfig.headerValue(wc.key, wc.mode);
        String nowJson = httpGet(WeatherConfig.nowUrl(wc.host, wc.key, wc.mode, cityId), hName, hVal);
        String dayJson = httpGet(WeatherConfig.dayUrl(wc.host, wc.key, wc.mode, cityId), hName, hVal);
        if (nowJson == null || dayJson == null) {
            dlog("B5 根因口径：天气请求失败（具体档位见紧邻的 D2 RESP code/len）");
            return null;
        }
        try {
            JSONObject nowRoot = new JSONObject(nowJson);
            dlog(WallpaperDiag.resp(PATH_NOW, 200, nowJson.length(),
                    nowRoot.optJSONObject("now") == null ? 0 : nowRoot.optJSONObject("now").length())); // D2：NOW 字段数
            // B5：业务 code 按字符串比较 "200"
            dlog("B5 NOW 业务code=" + nowRoot.optString("code", "") + "（按字符串比较 200）");
            if (!"200".equals(nowRoot.optString("code", ""))) return null;
            JSONObject now = nowRoot.optJSONObject("now");
            if (now == null) return null;

            JSONObject dayRoot = new JSONObject(dayJson);
            dlog(WallpaperDiag.resp(PATH_3D, 200, dayJson.length(),
                    dayRoot.optJSONArray("daily") == null ? 0 : dayRoot.optJSONArray("daily").length())); // D2：3D 字段数
            dlog("B5 3D 业务code=" + dayRoot.optString("code", "") + "（按字符串比较 200）");
            if (!"200".equals(dayRoot.optString("code", ""))) return null;
            JSONArray daily = dayRoot.optJSONArray("daily");
            if (daily == null || daily.length() == 0) return null;
            JSONObject d0 = daily.optJSONObject(0);
            if (d0 == null) return null;

            // .28：档位 icon 进设备 JSON（固件零动）；rawIcon 原始 code 仅供本地渲染双通道。
            String rawIcon = now.optString("icon", "");
            int icon = mapIcon(rawIcon);
            String text = now.optString("text", "");
            int temp = parseInt(now.optString("temp", ""), 0);
            int hi = parseInt(d0.optString("tempMax", ""), 0);
            int lo = parseInt(d0.optString("tempMin", ""), 0);
            int pop = parseInt(d0.optString("pop", ""), 0);

            // 观测日期取 now.updateTime 的日期段；异常时用本地今日兜底。
            String update = nowRoot.optString("updateTime", "");
            String obs = (update.length() >= 10) ? update.substring(0, 10) : today;

            // .27 v4：24h 逐时曲线为可选增强——拉取失败/字段缺失一律降级为 hourly=null，
            // 主图（高低温+图标）照出照推，绝不因曲线无数据整张失败。D2 REQ/RESP 一条不少。
            Hourly hourly = null;
            String hourlyJson = httpGet(
                    WeatherConfig.hourlyUrl(wc.host, wc.key, wc.mode, cityId), hName, hVal);
            if (hourlyJson != null) {
                hourly = parseHourly(hourlyJson);
            } else {
                dlog("B4 24h 可选增强降级：逐时接口失败，只画高低温+图标（主图照出）");
            }
            return new Weather(icon, rawIcon, text, temp, hi, lo, pop, obs, hourly);
        } catch (Exception e) {
            return null;
        }
    }

    /**
     * .27 v4：解析 24h hourly 数组为连续 12 个整点。业务 code 按字符串 "200"；
     * 任何字段缺失/不足 12 点返回 null（降级）。D2 RESP 由调用处补 fields 数。
     */
    private static Hourly parseHourly(String json) {
        try {
            JSONObject root = new JSONObject(json);
            dlog(WallpaperDiag.resp(PATH_24H, 200, json.length(),
                    root.optJSONArray("hourly") == null ? 0 : root.optJSONArray("hourly").length()));
            if (!"200".equals(root.optString("code", ""))) return null;
            JSONArray hourlyArr = root.optJSONArray("hourly");
            if (hourlyArr == null || hourlyArr.length() < HourlySpec.SAMPLE_COUNT) return null;
            int[] temps = new int[HourlySpec.SAMPLE_COUNT];
            int[] pops = new int[HourlySpec.SAMPLE_COUNT];
            String[] times = new String[HourlySpec.SAMPLE_COUNT];
            // .28 前提裁定：D2 pop 三态观测（只读，绝不改 pops 采集口径与降级）。
            // 三种「全 0」一行分开：字段不存在(nonnull=0) / 存在但全0(nonnull>0,max=0)
            // / 字段名不匹配解析失败(max=-2)。凭据生效有延迟，不因全0放宽任何判据。
            int popNonNull = 0, popMax = -1, popFirst = -1;
            int popHas = 0; // .29：真含 pop 键的点数（只看 has，不受 optInt 兜底污染）
            boolean popParseFail = false;
            // .30：降水量毫米口径（与 pop 并列），has("precip") 真检测，不写回任何采集口径。
            int precipHas = 0, precipNonNull = 0;
            double precipMax = -1d;
            for (int i = 0; i < HourlySpec.SAMPLE_COUNT; i++) {
                JSONObject h = hourlyArr.optJSONObject(i);
                if (h == null) return null;
                temps[i] = parseInt(h.optString("temp", ""), 0);
                if (h.has("pop")) popHas++; // 判据只看键存在——这是 .29 的真判据
                // .30 precip：只看 has + 可解析，统计真判据与最大值（毫米，一位小数）
                if (h.has("precip") && !h.isNull("precip")) {
                    precipHas++;
                    String ps = h.optString("precip", "");
                    if (!ps.isEmpty()) {
                        try {
                            double pv = Double.parseDouble(ps);
                            precipNonNull++;
                            if (pv > precipMax) precipMax = pv;
                        } catch (NumberFormatException ignored) { /* 解析失败不记有效点 */ }
                    }
                }
                boolean hasPop = h.has("pop") && !h.isNull("pop");
                String popStr = hasPop ? h.optString("pop", "") : "";
                if (hasPop && !popStr.isEmpty()) {
                    popNonNull++;
                    int pv = parseInt(popStr, Integer.MIN_VALUE);
                    if (pv == Integer.MIN_VALUE) {
                        popParseFail = true;
                    } else {
                        if (popMax < 0 || pv > popMax) popMax = pv;
                        if (popFirst < 0) popFirst = pv;
                    }
                }
                // 采集口径不变：字段缺失/解析失败仍落 0，供柱子整块隐藏判定。
                pops[i] = parseInt(popStr, 0);
                times[i] = h.optString("fxTime", "");
            }
            if (popParseFail) popMax = -2; // 解析失败标记，与「字段存在但全0(max=0)」区分
            dlog(WallpaperDiag.pop(popNonNull, popMax, popFirst));
            // .30：precip 两行诊断。max 一位小数；无有效值(全缺/解析失败)打 "-"。
            String precipMaxStr = precipMax < 0d ? "-" : String.format(java.util.Locale.US, "%.1f", precipMax);
            dlog(WallpaperDiag.precip(precipNonNull, precipMaxStr));
            dlog(WallpaperDiag.precipHas(precipHas, HourlySpec.SAMPLE_COUNT));
            return new Hourly(temps, pops, times, popHas, precipHas, precipMaxStr);
        } catch (Exception e) {
            return null;
        }
    }

    /**
     * 和风图标码 → 设备端 icon 档位（0..9）。和风 code 是 100~999 三段式；
     * 设备只认一个档号，渲染层按档号画简笔图标。分组按和风官方分段，
     * 只做「粗分类」，未知码一律 0（默认/未知档）。
     *
     *   0 未知/无数据   1 晴        2 多云      3 阴
     *   4 雨            5 雷阵雨    6 雪        7 雾
     *   8 霾            9 风/台风
     */
    private static int mapIcon(String code) {
        int c = parseInt(code, -1);
        if (c == 100) return 1;                                  // 晴
        if (c == 101) return 2;                                  // 多云
        if (c >= 102 && c <= 105) return 3;                      // 阴（含 105 雾转阴）
        if (c >= 300 && c <= 399) {
            return (c >= 304 && c <= 307) ? 5 : 4;              // 雷阵雨 / 雨
        }
        if (c >= 400 && c <= 499) return 6;                      // 雪
        if (c >= 500 && c <= 509) return 7;                      // 雾
        if (c >= 600 && c <= 699) return 8;                      // 霾
        if (c >= 700 && c <= 799) return 9;                      // 风/台风
        return 0;                                                // 未知
    }

    private static void saveWeather(Context ctx, Weather w) {
        try {
            JSONObject jo = new JSONObject();
            jo.put("icon", w.icon);
            jo.put("raw_icon", w.rawIcon); // .28：原始和风 code 随缓存，断网点 P9 也能双通道解析
            jo.put("text", w.text);
            jo.put("temp", w.temp);
            jo.put("temp_hi", w.tempHi);
            jo.put("temp_lo", w.tempLo);
            jo.put("pop", w.pop);
            jo.put("obs_date", w.obsDate);
            // .27 v4：逐时曲线随天气一并缓存——真机验收是断网点 P9，24h 拉取此时
            // 必然失败，若不缓存曲线则永远无法验收。写失败只影响下次回退。
            if (w.hourly != null && w.hourly.count() > 0) {
                JSONObject hj = new JSONObject();
                JSONArray jaT = new JSONArray(), jaP = new JSONArray(), jaTime = new JSONArray();
                for (int i = 0; i < w.hourly.count(); i++) {
                    jaT.put(w.hourly.temps[i]);
                    jaP.put(w.hourly.pops[i]);
                    jaTime.put(w.hourly.times == null ? "" : str(w.hourly.times[i]));
                }
                hj.put("temps", jaT); hj.put("pops", jaP); hj.put("times", jaTime);
                hj.put("pop_has", w.hourly.popHas); // .29：真判据随缓存，P9 断网仍打出 popHas
                hj.put("precip_has", w.hourly.precipHas); // .30：precip 真判据随缓存
                hj.put("precip_max", w.hourly.precipMax); // .30：precip 峰值随缓存
                jo.put("hourly", hj);
            }
            sp(ctx).edit().putString(CACHE_WEATHER_JSON, jo.toString()).apply();
        } catch (JSONException ignored) {
            // 缓存写不进去只影响下次回退，不影响本次结果
        }
    }

    /**
     * .28 O-9：读缓存天气。逐时曲线是「某日 12 个整点」的日粒度数据，跨日后必须失效——
     * 否则今晨断网会拿昨日缓存的 hourly 画成今日曲线，图上时刻与当日对不上。
     * 判据：缓存 obs_date（由 updateTime 日期段写入）与今日字符串相等才保留 hourly；
     * 不等或缺失 → hourly=null，只降级掉曲线，高低温/图标照常显示。
     * @param today 今日 yyyy-MM-dd；null/空时保守置 hourly=null（宁可少画不错画）。
     */
    private static Weather loadWeather(Context ctx, String today) {
        String raw = sp(ctx).getString(CACHE_WEATHER_JSON, "");
        if (raw == null || raw.isEmpty()) return null;
        try {
            JSONObject jo = new JSONObject(raw);
            String obs = jo.optString("obs_date", "");
            boolean sameDay = today != null && !today.isEmpty() && today.equals(obs);
            Hourly hourly = null;
            JSONObject hj = sameDay ? jo.optJSONObject("hourly") : null;
            if (!sameDay && jo.optJSONObject("hourly") != null) {
                dlog("O-9 逐时曲线跨日失效：缓存 obs_date=" + obs + " 今日=" + today + "，只降级曲线");
            }
            if (hj != null) {
                JSONArray jaT = hj.optJSONArray("temps");
                JSONArray jaP = hj.optJSONArray("pops");
                JSONArray jaTime = hj.optJSONArray("times");
                if (jaT != null && jaT.length() >= HourlySpec.SAMPLE_COUNT
                        && jaP != null && jaP.length() >= HourlySpec.SAMPLE_COUNT) {
                    int[] temps = new int[HourlySpec.SAMPLE_COUNT];
                    int[] pops = new int[HourlySpec.SAMPLE_COUNT];
                    String[] times = new String[HourlySpec.SAMPLE_COUNT];
                    for (int i = 0; i < HourlySpec.SAMPLE_COUNT; i++) {
                        temps[i] = jaT.optInt(i, 0);
                        pops[i] = jaP.optInt(i, 0);
                        times[i] = jaTime == null ? "" : jaTime.optString(i, "");
                    }
                    int popHas = hj.optInt("pop_has", HourlySpec.SAMPLE_COUNT); // 旧缓存无此键→默认全有
                    int precipHas = hj.optInt("precip_has", 0);   // 旧缓存无此键→0
                    String precipMax = hj.optString("precip_max", "-");
                    hourly = new Hourly(temps, pops, times, popHas, precipHas, precipMax);
                }
            }
            return new Weather(
                    jo.optInt("icon", 0),
                    jo.optString("raw_icon", ""), // .28：旧缓存无此字段→空串，渲染层靠 text 兜底
                    jo.optString("text", ""),
                    jo.optInt("temp", 0),
                    jo.optInt("temp_hi", 0),
                    jo.optInt("temp_lo", 0),
                    jo.optInt("pop", 0),
                    jo.optString("obs_date", ""),
                    hourly);
        } catch (Exception e) {
            return null;
        }
    }

    /* ========================= 通用工具 ========================= */

    private static int parseInt(String s, int def) {
        if (s == null || s.isEmpty()) return def;
        try {
            return Integer.parseInt(s.trim());
        } catch (NumberFormatException e) {
            return def;
        }
    }

    private static String str(String s) { return s == null ? "" : s.trim(); }

    /** 单参委托：无额外请求头（保留兼容）。 */
    private static String httpGet(String urlStr) {
        return httpGet(urlStr, null, null);
    }

    /**
     * 轻量 GET；任何失败返回 null 由调用方降级。D2：REQ/RESP 前后各一条（脱敏）。
     * B2：headerName/headerValue 非空时附加和风 X-QW-Api-Key 请求头（header 传参模式）。
     * B5 根因口径（.22 二档化）：非 2xx 按 WeatherConfig.httpFault() 分档标注——
     * 404+len0=请求路径错误（查 PATH_GEO）、401/403=凭据、无响应=host/网络。
     */
    private static String httpGet(String urlStr, String headerName, String headerValue) {
        HttpURLConnection conn = null;
        dlog(WallpaperDiag.req(urlStr)); // D2 请求前：URL 脱敏（key/location 在 query 已剥）
        try {
            URL url = new URL(urlStr);
            conn = (HttpURLConnection) url.openConnection();
            conn.setRequestMethod("GET");
            conn.setConnectTimeout(TIMEOUT_MS);
            conn.setReadTimeout(TIMEOUT_MS);
            conn.setInstanceFollowRedirects(false);
            if (headerName != null && headerValue != null) {
                conn.setRequestProperty(headerName, headerValue); // B2 header 模式
            }
            int code = conn.getResponseCode();
            if (code < 200 || code >= 300) {
                dlog(WallpaperDiag.resp(urlStr, code, 0, -1)); // D2 响应：非 2xx，无 body
                dlog("B5 判据：" + WeatherConfig.httpFault(code, 0)); // .22 二档化：路径/凭据/host网络
                return null;
            }
            String body = readAll(conn.getInputStream());
            dlog(WallpaperDiag.resp(urlStr, code,
                    body == null ? 0 : body.length(), -1)); // D2 响应：code/len；字段数由解析处补
            return body;
        } catch (Exception e) {
            dlog(WallpaperDiag.resp(urlStr, -1, 0, -1)); // D2 响应：异常
            dlog("B5 判据：" + WeatherConfig.httpFault(-1, 0)); // 无响应/连接异常 → host 或网络档
            return null;
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    private static String readAll(InputStream in) {
        if (in == null) return "";
        try {
            ByteArrayOutputStream bos = new ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            int total = 0;
            int n;
            while ((n = in.read(buf)) > 0) {
                total += n;
                bos.write(buf, 0, n);
                if (total >= MAX_BODY_BYTES) break;
            }
            return new String(bos.toByteArray(), UTF8);
        } catch (Exception e) {
            return "";
        } finally {
            try {
                in.close();
            } catch (Exception ignored) {
                // 关闭失败无需上报
            }
        }
    }
}
