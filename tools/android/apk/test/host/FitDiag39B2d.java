/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2d：pureSplit 分栏中间值诊断（令 §一第2项：avail/fit/每栏 L,R,Rvis,Rovf 必须打印）。
 * 只读 V3LayoutSpec 纯函数，不绘制；输出重定向到 fit_00039b2d.log。
 */
import com.cere.readpico.wallpaper.V3LayoutSpec;

public class FitDiag39B2d {
    public static void main(String[] args) {
        int rowH = V3LayoutSpec.pureRowH();
        int avail = V3LayoutSpec.pureAvail();
        int fit = V3LayoutSpec.todoFit(avail, rowH);
        System.out.println("### 39B-2d pureSplit 分栏中间值（宿主实测）");
        System.out.printf("avail=%d  rowH=%d  fit=todoFit(avail,rowH)=%d  cap=fit=%d%n",
                avail, rowH, fit, fit);
        System.out.printf("%-8s %-6s %-6s %-6s %-8s %-8s %-10s%n",
                "count", "L", "R", "Lovf", "Rvis", "Rovf", "汇总?");
        for (int n : new int[]{5, 20, 25, 30}) {
            int[] s = V3LayoutSpec.pureSplit(n, fit);
            System.out.printf("%-8d %-6d %-6d %-6d %-8d %-8d %-10s%n",
                    n, s[0], n - s[0], s[1], s[2], s[3], (s[3] > 0 ? "其余"+s[3]+"项" : "无"));
        }
        System.out.println("FIT_DIAG_OK");
    }
}
