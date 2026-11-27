/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2b：竖版 684×1216「生产路径」出图（宿主，test/host）。
 *
 * 目的：给「竖版逐字节不变」一个硬证明，且证明者本身是生产代码——
 * 上批的竖版 sha8 基线来自 RealLayout39A3Probe（AWT 平行实现），本批不再用它的读数。
 * 做法：同一份 HostRenderPortrait 分别对「HEAD 源码」与「本批源码」各跑一次，
 * 三档（legacy 4 值 / PICO 16 级 / DEFAULT）sha8 全等才算竖版零污染。
 */
import com.cere.readpico.wallpaper.*;

import java.io.FileOutputStream;
import java.util.ArrayList;
import java.util.List;

public class HostRenderPortrait {

    static final int W = 684, H = 1216;

    static String[] times(String day0, String day1) {
        String[] t = new String[12];
        for (int i = 0; i < 12; i++) {
            int hh = (9 + i) % 24;
            String d = (9 + i) < 24 ? day0 : day1;
            t[i] = d + "T" + (hh < 10 ? "0" + hh : String.valueOf(hh)) + ":00+08:00";
        }
        return t;
    }

    static WallpaperRenderer.Input input() {
        WallpaperRenderer.Input in = new WallpaperRenderer.Input();
        in.date = "2026-11-26";
        in.weekday = "周四";
        in.city = "杨浦";
        in.tempHi = "18";
        in.tempLo = "4";
        in.weatherText = "阴";
        in.icon = "104";
        in.hourlyTemps = new int[]{9, 10, 11, 12, 13, 14, 13, 12, 11, 10, 10, 10};
        in.hourlyPops = new int[]{10, 15, 20, 30, 40, 55, 60, 45, 30, 15, 5, 0};
        in.hourlyTimes = times("2026-11-26", "2026-11-27");
        in.hour = -1;
        List<WallpaperRenderer.Todo> todos = new ArrayList<WallpaperRenderer.Todo>();
        todos.add(new WallpaperRenderer.Todo("晨会", "09:00"));
        todos.add(new WallpaperRenderer.Todo("费用报销", "13:30"));
        todos.add(new WallpaperRenderer.Todo("项目签约", "16:30"));
        todos.add(new WallpaperRenderer.Todo("健身", "19:00"));
        in.todos = todos;
        in.todosMore = 0;
        return in;
    }

    static void emit(String dir, String tag, String name, byte[] png) throws Exception {
        if (png == null) throw new IllegalStateException("render null: " + name);
        String path = dir + "/" + tag + "-" + name + ".png";
        FileOutputStream fos = new FileOutputStream(path);
        try { fos.write(png); } finally { fos.close(); }
        System.out.println("PORTRAIT " + name + " bytes=" + png.length
                + " sha8=" + PushDedup.sha8(png) + " path=" + path);
    }

    public static void main(String[] args) throws Exception {
        String dir = args.length > 0 ? args[0] : "/workspace";
        String tag = args.length > 1 ? args[1] : "v39b2b-portrait";
        WallpaperRenderer.Input in = input();
        emit(dir, tag, "legacy4", WallpaperRenderer.render(in, W, H, false));
        emit(dir, tag, "pico16", WallpaperRenderer.render(in, W, H, RenderSpec.PICO));
        emit(dir, tag, "default", WallpaperRenderer.render(in, W, H, RenderSpec.DEFAULT));
        System.out.println("PORTRAIT_RENDER_OK");
    }
}
