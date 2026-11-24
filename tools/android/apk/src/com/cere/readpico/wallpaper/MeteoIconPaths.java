/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：32批 代码令六 D 组——Meteocons（line 风格，MIT）天气图标的矢量路径数据。
 *
 * 来源：github.com/basmilius/weather-icons，tag v1.5.0，
 *       design/line/export/wi_*.svg（静态 path，无 SMIL/渐变）。版权见 assets/meteocons/LICENSE-MIT.txt。
 *
 * 墨水屏化三步（数据层已完成其可完成部分）：
 *   ① 原 SVG 全为 fill="none" + stroke 描边 → 本类只取几何，颜色统一由渲染器描 0x00；
 *   ② 无 fill 色块（line 风格）→ 无需改白填充；
 *   ③ 源已是静态 path，无 SMIL/渐变 → 剥离完成。
 *
 * 本类零 android / 零 org.json 依赖，可宿主测。路径字符串在此解析为折线点集（viewBox 0..64），
 * 渲染器把点集等比缩放到温度区后 drawLines。曲线/圆弧以固定步数细分，保证各分辨率一致。
 */
package com.cere.readpico.wallpaper;

import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

public final class MeteoIconPaths {

    /** 一条描边折线（viewBox 0..64 坐标，x,y 交替）。 */
    public static final class Stroke {
        public final float[] pts;
        Stroke(float[] pts) { this.pts = pts; }
    }

    private MeteoIconPaths() {}

    /* ---- 天气码 → 图标名映射（覆盖集：晴昼夜/多云/阴/雨/雪/雷/雾）---- */

    /**
     * .28 图标双通道解析（Bug 必修）：
     *   主通道——按和风原始 icon code 查表（100 晴 / 101 多云 / 102 晴间多云 / 103 阴 / 104 …）；
     *   兜底通道——code 查不到（未知码/缺失）时按天气文字 text 关键字判定。
     * 【修的是什么】旧实现把设备档位（100 晴→1）喂给本表，档位码 1 未命中 → 落 default
     *  "cloudy"，于是「晴」被画成云。现数据层透传原始 code，且本表未知码返回 null
     *  交由 text 兜底，杜绝「任何 code 缺失都回退成云」。
     * 【硬判据】text=晴 → 必为 clear-day（太阳），不得因 code 缺失回退 cloudy。
     */
    public static String resolveIconName(int code, String text) {
        return resolveIconName(code, text, -1);  // 无时刻信息：按 code 原样（兼容旧调用）
    }

    /**
     * .31 O-14 昼夜判据重载：hour 为 0..23 的本地小时；<0 表示未知，不改写。
     * 夜间（hour<6 或 hour>=18）把晴/晴间多云的昼图标换成月亮系列，
     * 因为 100（晴）出现在夜画面上同样是错的，不能只靠 150 这种显式夜码。
     */
    public static String resolveIconName(int code, String text, int hour) {
        String byCode = iconNameFor(code);   // 主通道：未知码返回 null
        if (byCode == null) byCode = iconNameForText(text); // 兜底通道
        if (byCode == null) return null;
        if (isNight(hour)) {
            if ("clear-day".equals(byCode)) return "clear-night";
            if ("partly-cloudy-day".equals(byCode)) return "partly-cloudy-night";
        }
        return byCode;
    }

    /** .31：本地小时是否夜间（6:00~18:00 为昼，其余为夜）。hour<0 视为未知→昼。 */
    public static boolean isNight(int hour) {
        return hour >= 0 && (hour < 6 || hour >= 18);
    }

    /**
     * 和风原始 icon code → 图标名。未知码返回 null（不再默认 cloudy，防档位错位画成云）。
     * 判定顺序固定，和风分段官方口径；昼/夜由调用方按时间另行选 clear-night。
     * .31 O-14：150/151/153 晴夜→clear-night；152 多云夜→partly-cloudy-night。
     */
    public static String iconNameFor(int code) {
        if (code == 100) return "clear-day";
        if (code == 101) return "partly-cloudy-day";
        // .31 O-14：和风夜间码段 150~153 显式回到月亮系列（不看 text 的「晴」兜底）。
        if (code == 150 || code == 151 || code == 153) return "clear-night";
        if (code == 152) return "partly-cloudy-night";
        if (code >= 102 && code <= 105) return "cloudy";
        if (code >= 300 && code <= 399) {
            if (code >= 304 && code <= 307) return "thunderstorms";
            return "rain";
        }
        if (code >= 400 && code <= 499) return "snow";
        if (code >= 500 && code <= 509) return "fog";
        if (code >= 600 && code <= 699) return "fog";   // 霾→雾形
        if (code >= 700 && code <= 799) return "fog";   // 风→雾形兜底
        return null; // .28：未知码不再回退 cloudy，交 text 兜底
    }

    /**
     * .28 兜底通道：天气文字关键字 → 图标名。无匹配返回 null。
     * 判定顺序要害：「晴间多云」同含「晴」「多云」，但令归 sun，故先判「晴」再判「多云」。
     *  晴 / 晴间多云 → clear-day(sun)；多云 → partly-cloudy-day；
     *  阴 → cloudy(overcast，line 风格共用云形)；雨/雷 → rain；雪 → snow。
     */
    public static String iconNameForText(String text) {
        if (text == null || text.isEmpty()) return null;
        if (text.contains("晴")) return "clear-day";
        if (text.contains("多云")) return "partly-cloudy-day";
        if (text.contains("阴")) return "cloudy";       // overcast 以 line 云形表达
        if (text.contains("雷") || text.contains("雨")) return "rain";
        if (text.contains("雪")) return "snow";
        return null;
    }

    /** 夜间晴（由调用方按时间选定）：与 iconNameFor 的晴昼对应。 */
    public static final String NAME_CLEAR_NIGHT = "clear-night";

    /** 映射表覆盖的全部图标名（用于完整性单测）。 */
    public static final String[] ALL_ICONS = {
            "clear-day", "clear-night", "partly-cloudy-day", "partly-cloudy-night", "cloudy",
            "rain", "snow", "thunderstorms", "fog"
    };

    /** 取某图标的描边折线集合；未知名返回空列表。 */
    public static List<Stroke> strokes(String name) {
        String[] segs = DATA.get(name);
        if (segs == null) return Collections.emptyList();
        List<Stroke> out = new ArrayList<Stroke>();
        for (String s : segs) {
            if (s == null || s.length() == 0) continue;
            char kind = s.charAt(0);
            String body = s.substring(1);
            if (kind == 'P') out.add(parsePath(body));
            else if (kind == 'L') out.add(parseLine(body));
            else if (kind == 'G') out.add(parsePolygon(body));
        }
        return out;
    }

    /* ============================ 数据 ============================ */
    /* 格式：P(path d 串) / L(x1,y1,x2,y2) / G(x0,y0,x1,y1,...)。由 official SVG 生成。 */
    private static final Map<String, String[]> DATA = new LinkedHashMap<String, String[]>();
    static {
        // ==== clear-day ====
        DATA.put("clear-day", new String[] {
            P("M32,23.36A8.64,8.64,0,1,1,23.36,32,8.66,8.66,0,0,1,32,23.36m0-3A11.64,11.64,0,1,0,43.64,32,11.64,11.64,0,0,0,32,20.36Z"),
            L(32f,15.71f,32f,9.5f), L(32f,54.5f,32f,48.29f),
            L(43.52f,20.48f,47.91f,16.09f), L(16.09f,47.91f,20.48f,43.52f),
            L(20.48f,20.48f,16.09f,16.09f), L(47.91f,47.91f,43.52f,43.52f),
            L(15.71f,32f,9.5f,32f), L(54.5f,32f,48.29f,32f),
        });
        // ==== clear-night ====
        DATA.put("clear-night", new String[] {
            P("M46.66,36.2A16.66,16.66,0,0,1,29.88,19.65a16.29,16.29,0,0,1,.55-4.15A16.56,16.56,0,1,0,48.5,36.1C47.89,36.16,47.28,36.2,46.66,36.2Z"),
        });
        // ==== partly-cloudy-day ====
        DATA.put("partly-cloudy-day", new String[] {
            P("M19,20.05A3.95,3.95,0,1,1,15.05,24,4,4,0,0,1,19,20.05m0-2A5.95,5.95,0,1,0,25,24,5.95,5.95,0,0,0,19,18.05Z"),
            P("M46.5,31.5l-.32,0a10.49,10.49,0,0,0-19.11-8,7,7,0,0,0-10.57,6,7.21,7.21,0,0,0,.1,1.14A7.5,7.5,0,0,0,18,45.5a4.19,4.19,0,0,0,.5,0v0h28a7,7,0,0,0,0-14Z"),
            L(19f,15.67f,19f,12.5f), L(19f,35.5f,19f,32.33f),
            L(24.89f,18.11f,27.13f,15.87f), L(10.87f,31.13f,13.11f,28.89f),
            L(26f,19f,29.5f,19f), L(7f,19f,10.5f,19f),
            L(20.5f,43f,20.5f,46.5f), L(41.5f,43f,41.5f,46.5f),
        });
        // ==== partly-cloudy-night (.31 O-14：月牙 + 云，复用 clear-night 月牙与 cloudy 云形) ====
        DATA.put("partly-cloudy-night", new String[] {
            P("M34.5,29.2A9.5,9.5,0,0,1,25.1,19.9a9.3,9.3,0,0,1,.3-2.4A9.45,9.45,0,1,0,36.8,29C36.1,29.1,35.3,29.2,34.5,29.2Z"),
            P("M47.5,45.5H50a6,6,0,0,0,0-12h-.4a9,9,0,0,0-16.4-6.4A6,6,0,0,0,21,29a6.5,6.5,0,0,0,.5,13.5Z"),
        });
        // ==== cloudy ====
        DATA.put("cloudy", new String[] {
            P("M43.67,45.5H46.5a7,7,0,0,0,0-14h-.5a10.5,10.5,0,0,0-19.1-7.5A7,7,0,0,0,16.5,30a7.5,7.5,0,0,0,.5,15.5Z"),
        });
        // ==== rain ====
        DATA.put("rain", new String[] {
            P("M43.67,45.5H46.5a7,7,0,0,0,0-14l-.32,0a10.49,10.49,0,0,0-19.11-8,7,7,0,0,0-10.57,6,7.21,7.21,0,0,0,.1,1.14A7.5,7.5,0,0,0,18,45.5a4.19,4.19,0,0,0,.5,0v0"),
            L(24.39f,43.03f,23.61f,47.97f), L(31.39f,43.03f,30.61f,47.97f),
            L(38.39f,43.03f,37.61f,47.97f),
        });
        // ==== snow ====
        DATA.put("snow", new String[] {
            P("M43.67,45.5H46.5a7,7,0,0,0,0-14l-.32,0a10.49,10.49,0,0,0-19.11-8,7,7,0,0,0-10.57,6,7.21,7.21,0,0,0,.1,1.14A7.5,7.5,0,0,0,18,45.5a4.19,4.19,0,0,0,.5,0v0"),
            P("M26,49l0,6M23,52l6,0M23.9,49.9l4.2,4.2M28.1,49.9l-4.2,4.2"),
            P("M38,49l0,6M35,52l6,0M35.9,49.9l4.2,4.2M40.1,49.9l-4.2,4.2"),
            P("M50,49l0,6M47,52l6,0M47.9,49.9l4.2,4.2M52.1,49.9l-4.2,4.2"),
        });
        // ==== thunderstorms ====
        DATA.put("thunderstorms", new String[] {
            P("M43.67,45.5H46.5a7,7,0,0,0,0-14l-.32,0a10.49,10.49,0,0,0-19.11-8,7,7,0,0,0-10.57,6,7.21,7.21,0,0,0,.1,1.14A7.5,7.5,0,0,0,18,45.5a4.19,4.19,0,0,0,.5,0v0"),
            G(33f,43f,29f,50f,34f,50f,31f,57f,39f,48f,34f,48f,37f,43f),
        });
        // ==== fog ====
        DATA.put("fog", new String[] {
            P("M43.67,38.5H46.5a7,7,0,0,0,0-14l-.32,0a10.49,10.49,0,0,0-19.11-8,7,7,0,0,0-10.57,6,7.21,7.21,0,0,0,.1,1.14A7.5,7.5,0,0,0,18,38.5a4.19,4.19,0,0,0,.5,0v0"),
            L(13f,45f,51f,45f), L(17f,51f,47f,51f),
        });
    }

    private static String P(String d) { return "P" + d; }
    private static String L(float x1,float y1,float x2,float y2) {
        return "L" + x1 + "," + y1 + "," + x2 + "," + y2;
    }
    private static String G(float... xy) {
        StringBuilder sb = new StringBuilder("G");
        for (int i = 0; i < xy.length; i++) { if (i > 0) sb.append(','); sb.append(xy[i]); }
        return sb.toString();
    }

    /* ============================ 解析器 ============================ */
    /* 支持 M/m/L/l/H/h/V/v/C/c/S/s/Q/q/T/t/A/a/Z/z；曲线与圆弧细分。 */

    private static Stroke parseLine(String body) {
        String[] p = body.split(",");
        return new Stroke(new float[] { f(p,0), f(p,1), f(p,2), f(p,3) });
    }

    private static Stroke parsePolygon(String body) {
        String[] p = body.split(",");
        float[] pts = new float[p.length];
        for (int i = 0; i < p.length; i++) pts[i] = Float.parseFloat(p[i].trim());
        return new Stroke(pts);
    }

    private static float f(String[] a, int i) { return Float.parseFloat(a[i].trim()); }

    /** 解析 path d 串为一条或多条折线；为简化合并为一条点序列，Z 用闭合点。 */
    private static Stroke parsePath(String d) {
        PathParser pp = new PathParser(d);
        return new Stroke(pp.parse());
    }

    /** 极简 SVG path 解析器（绝对/相对 + 曲线细分），输出 viewBox 坐标折线。 */
    private static final class PathParser {
        private final String s;
        private int i = 0;
        private float cx = 0, cy = 0, sx = 0, sy = 0;
        private char prevCmd = 0;
        private float lastCubicCx = 0, lastCubicCy = 0; // 供 S/s 反射控制点
        private final List<Float> out = new ArrayList<Float>();

        PathParser(String s) { this.s = s; }

        float[] parse() {
            while (i < s.length()) {
                skipSep();
                if (i >= s.length()) break;
                char c = s.charAt(i);
                if (isCmd(c)) { i++; skipSep(); }
                else c = implicitCmd();
                step(c);
            }
            float[] r = new float[out.size()];
            for (int k = 0; k < out.size(); k++) r[k] = out.get(k);
            return r;
        }

        private boolean isCmd(char c) { return "MmLlHhVvCcSsQqTtAaZz".indexOf(c) >= 0; }
        private char implicitCmd() {
            switch (prevCmd) {
                case 'M': return 'L'; case 'm': return 'l';
                case 'C': return 'S'; case 'c': return 's';
                case 'Q': return 'T'; case 'q': return 't';
                default: return prevCmd;
            }
        }
        private void skipSep() { while (i < s.length() && (s.charAt(i)==' '||s.charAt(i)==','||s.charAt(i)=='\n'||s.charAt(i)=='\t')) i++; }
        private boolean more() { skipSep(); return i < s.length() && !isCmd(s.charAt(i)); }
        private float num() { skipSep(); int st=i; if (s.charAt(i)=='-'||s.charAt(i)=='+') i++;
            boolean dot=false; while(i<s.length()){char c=s.charAt(i);
                if(c>='0'&&c<='9'){i++;continue;} if(c=='.'&&!dot){dot=true;i++;continue;} break;}
            return Float.parseFloat(s.substring(st,i)); }

        private void step(char c) {
            switch (c) {
                case 'M': case 'm': {
                    float x=num(), y=num();
                    if (c=='m'){x+=cx;y+=cy;}
                    cx=x;cy=y;sx=x;sy=y;moveTo(x,y);prevCmd=c;
                    while(more()){ x=num();y=num(); if(c=='m'){x+=cx;y+=cy;} cx=x;cy=y;lineTo(x,y); }
                    break;
                }
                case 'L': case 'l': {
                    while(more()){float x=num(),y=num(); if(c=='l'){x+=cx;y+=cy;} cx=x;cy=y;lineTo(x,y);} prevCmd=c; break;
                }
                case 'H': case 'h': {
                    while(more()){float x=num(); if(c=='h')x+=cx; cx=x;lineTo(cx,cy);} prevCmd=c; break;
                }
                case 'V': case 'v': {
                    while(more()){float y=num(); if(c=='v')y+=cy; cy=y;lineTo(cx,cy);} prevCmd=c; break;
                }
                case 'C': case 'c': {
                    while(more()){
                        float x1=num(),y1=num(),x2=num(),y2=num(),x=num(),y=num();
                        if(c=='c'){x1+=cx;y1+=cy;x2+=cx;y2+=cy;x+=cx;y+=cy;}
                        cubic(cx,cy,x1,y1,x2,y2,x,y); lastCubicCx=x2;lastCubicCy=y2; cx=x;cy=y;
                    } prevCmd=c; break;
                }
                case 'S': case 's': {
                    while(more()){
                        float x2=num(),y2=num(),x=num(),y=num();
                        float x1=2*cx-lastCubicCx, y1=2*cy-lastCubicCy;
                        if(c=='s'){x2+=cx;y2+=cy;x+=cx;y+=cy;}
                        cubic(cx,cy,x1,y1,x2,y2,x,y); lastCubicCx=x2;lastCubicCy=y2; cx=x;cy=y;
                    } prevCmd=c; break;
                }
                case 'Q': case 'q': {
                    while(more()){
                        float qx=num(),qy=num(),x=num(),y=num();
                        if(c=='q'){qx+=cx;qy+=cy;x+=cx;y+=cy;}
                        float x1=cx+2*(qx-cx)/3, y1=cy+2*(qy-cy)/3;
                        float x2=x+2*(qx-x)/3, y2=y+2*(qy-y)/3;
                        cubic(cx,cy,x1,y1,x2,y2,x,y); cx=x;cy=y;
                    } prevCmd=c; break;
                }
                case 'T': case 't': {
                    while(more()){
                        float x=num(),y=num(); if(c=='t'){x+=cx;y+=cy;}
                        lineTo(x,y); cx=x;cy=y;
                    } prevCmd=c; break;
                }
                case 'A': case 'a': {
                    while(more()){
                        float rx=num(),ry=num(),rot=num(),large=num(),sweep=num(),x=num(),y=num();
                        if(c=='a'){x+=cx;y+=cy;}
                        arc(cx,cy,rx,ry,rot,large!=0,sweep!=0,x,y); cx=x;cy=y;
                    } prevCmd=c; break;
                }
                case 'Z': case 'z': {
                    lineTo(sx,sy); cx=sx;cy=sy; prevCmd=c; break;
                }
                default: // 未知字符跳过，避免死循环
                    i++; break;
            }
        }

        private void moveTo(float x,float y){ out.add(x); out.add(y); }
        private void lineTo(float x,float y){ out.add(x); out.add(y); }

        private void cubic(float x0,float y0,float x1,float y1,float x2,float y2,float x3,float y3){
            int n=12;
            for(int k=1;k<=n;k++){
                float t=k/(float)n, u=1-t;
                float x=u*u*u*x0+3*u*u*t*x1+3*u*t*t*x2+t*t*t*x3;
                float y=u*u*u*y0+3*u*u*t*y1+3*u*t*t*y2+t*t*t*y3;
                out.add(x); out.add(y);
            }
        }

        /** SVG 椭圆弧近似：按半径旋转 + 扫掠方向做角度采样（端点圆弧足够精确）。 */
        private void arc(float x0,float y0,float rx,float ry,float rotDeg,boolean large,boolean sweep,float x1,float y1){
            float xr=Math.abs(rx), yr=Math.abs(ry);
            if(xr<0.0001f||yr<0.0001f){ out.add(x1);out.add(y1);return; }
            double phi=Math.toRadians(rotDeg);
            double cosP=Math.cos(phi), sinP=Math.sin(phi);
            double dx=(x0-x1)/2.0, dy=(y0-y1)/2.0;
            double x1p=cosP*dx+sinP*dy, y1p=-sinP*dx+cosP*dy;
            double lam=(x1p*x1p)/(xr*xr)+(y1p*y1p)/(yr*yr);
            if(lam>1){ double s=Math.sqrt(lam); xr*=s; yr*=s; }
            double num=xr*xr*yr*yr-xr*xr*y1p*y1p-yr*yr*x1p*x1p;
            double den=xr*xr*y1p*y1p+yr*yr*x1p*x1p;
            double co=Math.sqrt(Math.max(0,num/den));
            if(large==sweep) co=-co;
            double cxp=co*xr*y1p/yr, cyp=-co*yr*x1p/xr;
            double cx=cosP*cxp-sinP*cyp+(x0+x1)/2.0;
            double cy=sinP*cxp+cosP*cyp+(y0+y1)/2.0;
            double a1=Math.atan2((y1p-cyp)/yr,(x1p-cxp)/xr);
            double da=Math.atan2((-y1p-cyp)/yr,(-x1p-cxp)/xr)-a1;
            if(!sweep && da>0) da-=2*Math.PI;
            if(sweep && da<0) da+=2*Math.PI;
            int n=Math.max(6,(int)(Math.abs(da)*8));
            for(int k=1;k<=n;k++){
                double a=a1+da*k/n;
                double px=cx+cosP*xr*Math.cos(a)-sinP*yr*Math.sin(a);
                double py=cy+sinP*xr*Math.cos(a)+cosP*yr*Math.sin(a);
                out.add((float)px); out.add((float)py);
            }
        }
    }
}
