/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2c：横版「生产路径」出图（宿主，test/host，不进 APK）。
 *
 * 与 2b 相同：直接调 WallpaperRenderer.render(in, 768, 552, RenderSpec.EEGO)，
 * 绘制/量化/PNG 编码全走生产链，android.* 由 test/host 替身承载。
 *
 * 本批出 5 档：
 *   normal 19/10 + 5 条、extreme -12/-9 + 5 条、pure5 无天气 + 5 条、
 *   pure20 无天气 + 20 条（双栏分配关键样本）。
 *
 * 用法：java -cp <host-classes> HostRender39B2c <outDir> [tag]
 */
import com.cere.readpico.wallpaper.*;

import java.io.FileOutputStream;
import java.util.ArrayList;
import java.util.List;

public class HostRender39B2c {

    static final int W = 768, H = 552;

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
            {"14:00", "会议"}, {"17:00", "总结"}, {"10:30", "客户回访"}, {"20:00", "遛狗"},
            {"06:50", "早餐"}, {"13:00", "午休"}, {"16:00", "取件"}, {"22:00", "洗漱"}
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

    static WallpaperRenderer.Input pureInput(int todoN) {
        WallpaperRenderer.Input in = new WallpaperRenderer.Input();
        in.city = CITY;
        in.date = DATE;
        in.weekday = WEEK;
        in.weatherText = null;
        in.tempHi = null;
        in.tempLo = null;
        in.icon = null;
        in.todos = todos(todoN);
        in.todosMore = 0;
        in.hour = 10;
        return in;
    }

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
        String tag = args.length > 1 ? args[1] : "v39b2c";
        write(dir, tag + "-normal", input("19", "10", 5));
        write(dir, tag + "-extreme", input("-12", "-9", 5));
        write(dir, tag + "-pure5", pureInput(5));
        write(dir, tag + "-pure20", pureInput(20));
        System.out.println("PROD_RENDER_OK");
    }
}
