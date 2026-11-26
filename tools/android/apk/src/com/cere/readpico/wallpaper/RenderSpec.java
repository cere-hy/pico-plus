package com.cere.readpico.wallpaper;

/**
 * 000-39A：渲染规格对象（零 Android 依赖的纯值类，宿主可直接断言）。
 *
 * 三个正交参数：colorType（承载格式）、levels（量化目标值显式数组）、dither（抖动算法）。
 *
 * 设计约束（令文 §二.1）：
 *  - levels 必须存成显式数组，不用步长常量推导——将来视觉等距标定可直接换值；
 *    数组须满足「首值 0x00、末值 0xFF、严格递增」的值域闭包，构造时校验。
 *  - 设备分派：pico = 16 级步长17 / GRAY8 / NONE；EEGO = 4 级步长85 / PALETTE / ORDERED。
 *  - EEGO palette 编不出来时降级 GRAY8 + 均匀 4 级（00/55/AA/FF），不是放弃适配。
 *
 * 注：本类是参数载体，量化/编码的实际执行在 GrayQuantizer / PalettePngEncoder / GrayPngEncoder。
 */
public final class RenderSpec {

    public enum ColorType { GRAY8, PALETTE }

    public enum Dither { NONE, ORDERED, FS }

    /** pico 现行：16 灰阶直出（0,17,...,255）、8-bit 灰度、无抖动。 */
    public static final RenderSpec PICO = new RenderSpec(ColorType.GRAY8, levelsUniform(16), Dither.NONE);
    /** EEGO 目标：4 级均匀（00/55/AA/FF）、palette 索引 PNG、有序抖动。 */
    public static final RenderSpec EEGO = new RenderSpec(ColorType.PALETTE, levelsUniform(4), Dither.ORDERED);
    /** EEGO 降级：palette 编不出/设备拒收时改 8-bit 灰度 4 级，仍是均匀值（绝不退回 00/40/80/FF）。 */
    public static final RenderSpec EEGO_GRAY8 = new RenderSpec(ColorType.GRAY8, levelsUniform(4), Dither.ORDERED);

    /**
     * 000-39A-2 第2项：未知/空设备的保守默认规格 GRAY8 / 4 级 / ORDERED。
     * 16 级是「设备声明了才给」的能力，不是默认待遇——给未知 4 级屏发 16 档图
     * 等于让固件二次量化，破「APK 保证最终值域、固件不二次量化」契约。
     * 语义独立于 EEGO_GRAY8（那是 palette 降级）；二者参数相同但来源不同。
     */
    public static final RenderSpec DEFAULT = new RenderSpec(ColorType.GRAY8, levelsUniform(4), Dither.ORDERED);

    /**
     * 000-39A-2 第1项：8 级写死值表 = round(i*255/7)，255/7 不整除故显式给出，
     * 不用步长常量推导（避免各写各的）。仅当真实版面实测落入 >32KB 降级档时启用；
     * 本批实测 16 级 14257 B < 20KB，该表写死备查、降级不启用。
     */
    public static final int[] LEVELS_8 = {0x00, 0x24, 0x49, 0x6D, 0x92, 0xB6, 0xDB, 0xFF};

    public final ColorType colorType;
    public final int[] levels;      // 量化目标值（0..255），显式数组
    public final Dither dither;

    private RenderSpec(ColorType colorType, int[] levels, Dither dither) {
        if (colorType == null || dither == null || levels == null || levels.length == 0) {
            throw new IllegalArgumentException("RenderSpec: null/empty param");
        }
        if (levels[0] != 0x00 || levels[levels.length - 1] != 0xFF) {
            throw new IllegalArgumentException("RenderSpec: levels 值域闭包必须首0x00末0xFF");
        }
        for (int i = 1; i < levels.length; i++) {
            if (levels[i] <= levels[i - 1] || levels[i] < 0 || levels[i] > 255) {
                throw new IllegalArgumentException("RenderSpec: levels 必须严格递增且在0..255");
            }
        }
        this.colorType = colorType;
        this.levels = levels.clone();
        this.dither = dither;
    }

    /** 工厂：按参数构造（供四档规格断言与将来视觉标定换值；同样做闭包校验）。 */
    public static RenderSpec create(ColorType colorType, int[] levels, Dither dither) {
        return new RenderSpec(colorType, levels, dither);
    }

    /** 生成 n 级均匀值表：0, 255/(n-1), ..., 255（含端点）。 */
    public static int[] levelsUniform(int n) {
        if (n < 2) throw new IllegalArgumentException("levelsUniform: n<2");
        int[] a = new int[n];
        for (int i = 0; i < n; i++) a[i] = (int) Math.round(i * 255.0 / (n - 1));
        a[0] = 0;
        a[n - 1] = 255;
        return a;
    }

    /** 把灰度值映射到最近的量化级（返回 levels 中的某个值）。 */
    public int quantize(int gray) {
        int v = gray & 0xFF;
        int best = levels[0], dist = Integer.MAX_VALUE;
        for (int i = 0; i < levels.length; i++) {
            int d = Math.abs(v - levels[i]);
            if (d < dist) { dist = d; best = levels[i]; }
            if (d == 0) break;
        }
        return best;
    }

    /** 日志规格串：WALLPAPER|spec|colorType=PALETTE|levels=4|dither=ORDERED。 */
    public String specLine() {
        return "WALLPAPER|spec|colorType=" + colorType
                + "|levels=" + levels.length + "|dither=" + dither;
    }

    /** 稳定指纹：把参数编进一个字符串，供宿主断言「不同规格不同哈希」的对照（非 PNG 内容哈希）。 */
    public String key() {
        StringBuilder sb = new StringBuilder(colorType.name()).append(':').append(dither.name()).append(':');
        for (int i = 0; i < levels.length; i++) {
            if (i > 0) sb.append(',');
            sb.append(levels[i]);
        }
        return sb.toString();
    }

    @Override
    public String toString() { return key(); }
}
