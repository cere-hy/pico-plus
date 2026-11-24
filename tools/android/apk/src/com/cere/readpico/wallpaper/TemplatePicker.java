package com.cere.readpico.wallpaper;

/**
 * 32批 §3.5：两档模板按屏幕面积自动选（纯逻辑，不依赖 android.jar，可宿主测）。
 * 大面积（≥ 阈值）用详尽档，小面积用紧凑档。阈值取 684×1216 ≈ 83 万像素的一半。
 */
public final class TemplatePicker {

    public enum Template { COMPACT, FULL }
    public static final int AREA_THRESHOLD = 400_000; // 像素

    private TemplatePicker() {}

    public static Template pick(int width, int height) {
        if (width <= 0 || height <= 0) return Template.COMPACT;
        long area = (long) width * height;
        return area >= AREA_THRESHOLD ? Template.FULL : Template.COMPACT;
    }

    /** 待办显示上限（两档都 ≤5，超出「＋N」）。 */
    public static int todoLimit(Template t) { return 5; }
}
