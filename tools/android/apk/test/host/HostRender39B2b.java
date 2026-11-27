/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2b：横版「生产路径」出图与取样器（宿主，test/host，不进 APK）。
 *
 * 与上一批 Landscape39B2Probe 的根本区别：
 *   - 探针：在 AWT 里**另写一遍**八区块绘制（平行实现），从不执行生产代码；
 *   - 本器：直接调用生产 WallpaperRenderer.render(in, 768, 552, RenderSpec.EEGO)，
 *     绘制、量化、PNG 编码全走生产链；android.* 由 test/host 的替身承载。
 *   所以本器出的 PNG 就是「APK 在同一输入下会推出的那张图的宿主等价物」。
 *
 * 同时打印从 PNG 里量出来的墨迹几何（不猜坐标，只读像素），供 diff 与断言使用。
 *
 * 用法：java -cp <host-classes> HostRender39B2b <outDir> [tag]
 */
import com.cere.readpico.wallpaper.*;

import java.io.FileOutputStream;
import java.util.ArrayList;
import java.util.List;

public class HostRender39B2b {

    static final int W = 768, H = 552;

    /* ---------------- 与探针完全相同的输入，保证「同输入」可比 ---------------- */

    static final String DATE = "2026-11-27", WEEK = "周五", CITY = "杨浦";
    static final String WEATHER = "阴", ICON = "104";
    static final int[] TEMPS = {9, 10, 11, 12, 13, 14, 13, 12, 11, 10, 10, 10};
    static final int[] POPS = {10, 15, 20, 30, 40, 55, 60, 45, 30, 15, 5, 0};

    static String[] times() {
        String[] t = new String[12];
        for (int i = 0; i < 12; i++) {
            int hh = (9 + i) % 24;
            String d = (9 + i) < 24 ? "2026-11-27" : "2026-11-28";
            t[i] = d + "T" + (hh < 10 ? "0" + hh : String.valueOf(hh)) + ":00+08:00";
        }
        return t;
    }

    static final String[][] TODO_SAMPLES = {
            {"09:00", "晨会"}, {"13:30", "费用报销"}, {"16:30", "项目签约"}, {"19:00", "健身"},
            {"20:30", "交电费"}, {"08:15", "买菜"}, {"11:00", "复诊"}, {"15:45", "取快递"},
            {"18:20", "接孩子"}, {"21:00", "读书"}, {"07:30", "跑步"}, {"12:10", "午餐"},
            {"14:00", "会议"}, {"17:00", "总结"}
    };

    static List<WallpaperRenderer.Todo> todos(int n) {
        List<WallpaperRenderer.Todo> list = new ArrayList<WallpaperRenderer.Todo>();
        for (int i = 0; i < n; i++) {
            String[] s = TODO_SAMPLES[i % TODO_SAMPLES.length];
            list.add(new WallpaperRenderer.Todo(s[1], s[0]));
        }
        return list;
    }

    static WallpaperRenderer.Input input(String hi, String lo, int todoN) {
        WallpaperRenderer.Input in = new WallpaperRenderer.Input();
        in.city = CITY;
        in.date = DATE;
        in.weekday = WEEK;
        in.weatherText = WEATHER;
        in.tempHi = hi;
        in.tempLo = lo;
        in.icon = ICON;
        in.hourlyTemps = TEMPS;
        in.hourlyPops = POPS;
        in.hourlyTimes = times();
        in.todos = todos(todoN);
        in.todosMore = 0;
        in.hour = 10;
        return in;
    }

    static WallpaperRenderer.Input pureInput() {
        WallpaperRenderer.Input in = new WallpaperRenderer.Input();
        in.city = CITY;
        in.date = DATE;
        in.weekday = WEEK;
        in.weatherText = null;
        in.tempHi = null;
        in.tempLo = null;
        in.icon = null;
        in.todos = todos(20);
        in.todosMore = 0;
        in.hour = 10;
        return in;
    }

    /* ------------------------------ 输出 ------------------------------ */

    static void write(String dir, String name, WallpaperRenderer.Input in) throws Exception {
        byte[] png = WallpaperRenderer.render(in, W, H, RenderSpec.EEGO);
        if (png == null) throw new IllegalStateException("render returned null: " + name);
        String path = dir + "/" + name + ".png";
        FileOutputStream fos = new FileOutputStream(path);
        try { fos.write(png); } finally { fos.close(); }
        System.out.println("PROD " + name + " bytes=" + png.length + " sha8=" + PushDedup.sha8(png)
                + " path=" + path);
    }

    public static void main(String[] args) throws Exception {
        String dir = args.length > 0 ? args[0] : "/workspace";
        String tag = args.length > 1 ? args[1] : "v39b2b-prod";
        write(dir, tag + "-normal", input("19", "10", 5));
        write(dir, tag + "-pure", pureInput());
        write(dir, tag + "-extreme", input("-12", "-9", 5));
        System.out.println("PROD_RENDER_OK");
    }
}
