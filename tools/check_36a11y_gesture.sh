#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
#
# 36 批 · 组 33a（38 批随改）—— 无障碍「能力声明」配置牙。
#
# 38 批变更（登记在案，不是悄悄改判据）：
#   ② 层原文是「canRetrieveWindowContent 仍为 false」——**36 批旧断言作废**。
#   网格遥控预研要读控件树，本批把该能力改成 true；② 层随之改为验 true，
#   并新增 36a：产物二进制 XML 同时含 canRetrieveWindowContent=true。
#   这是唯一一次「扩大权限面」的改动，理由与约束写在 res/xml/remote_a11y_config.xml
#   头注（不读文本、面板告知、判据随批）。
#
# 咬的事实：`dispatchGesture`（PAGE）要求服务声明 android:canPerformGestures="true"，
# 而 `performGlobalAction`（BACK/HOME）不需要。000-44 建服务时只验了 BACK/HOME，
# 这条属性从未声明，35 批 PAGE 因此恒 false 且完全静默 —— 单测全绿、真机不动。
#
# 三层判据（缺一层就有绕过口）：
#   ① 源码 XML 有这条属性（改文件当时就红）
#   ② 38 批：canRetrieveWindowContent=true 已在源码声明（节点抓取硬前置）；
#      事件订阅面仍 typeAllMask（本批不动事件配置）
#   ③ 产物 APK 的**编译后**二进制 XML 里有这条属性（防「源码改了没重打包」/ 被别的 xml 顶掉）
#
# ③ 需要 aapt2 与一个已构建的 APK；没有产物时跳过并明说（不算过），由 build-apk.sh
# 在每次出件后强制带 APK 调用，所以「出件」这条路上 ③ 永不缺席。
#
# 用法：bash tools/check_36a11y_gesture.sh [apk路径]

set -uo pipefail
cd "$(dirname "$0")/.."

CFG=tools/android/apk/res/xml/remote_a11y_config.xml
MAN=tools/android/apk/AndroidManifest.xml
APK=${1:-tools/android/apk/ReadPicoPush.apk}
SDK="${ANDROID_HOME:-/opt/android-sdk}"
AAPT2="$SDK/build-tools/34.0.0/aapt2"

fail=0
ok()  { echo "  33a PASS  $1"; }
red() { echo "  33a FAIL  $1"; fail=1; }

[ -f "$CFG" ] || { echo "missing $CFG"; exit 2; }

# ── ① 源码声明 ───────────────────────────────────────────────────────────────
if grep -q 'android:canPerformGestures="true"' "$CFG"; then
    ok "① 源码 remote_a11y_config.xml 声明 canPerformGestures=\"true\""
else
    red "① 源码缺 android:canPerformGestures=\"true\" —— dispatchGesture 会恒返回 false"
fi

# ── ② 38 批：节点抓取前置（36 批旧断言「仍为 false」已作废） ──────────────────
if grep -q 'android:canRetrieveWindowContent="true"' "$CFG"; then
    ok "② 已声明 canRetrieveWindowContent=\"true\"（38 批节点抓取前置；36 批旧断言作废）"
else
    red "② 缺 canRetrieveWindowContent=\"true\" —— getRootInActiveWindow 会恒返回 null"
fi
if grep -q 'android:accessibilityEventTypes="typeAllMask"' "$CFG"; then
    ok "② 事件订阅面未变（typeAllMask；39 批起 onAccessibilityEvent 只把窗口变化转给网格会话）"
else
    red "② 事件订阅面被改动（accessibilityEventTypes 非 typeAllMask）"
fi

# ── minSdk 门槛（dispatchGesture 自 API 24 起） ──────────────────────────────
minsdk=$(sed -n 's/.*android:minSdkVersion="\([0-9]*\)".*/\1/p' "$MAN" | head -1)
if [ -n "$minsdk" ] && [ "$minsdk" -ge 24 ]; then
    ok "minSdk=$minsdk ≥ 24（dispatchGesture 可用）"
else
    red "minSdk=${minsdk:-未取到} < 24 —— dispatchGesture 不可用"
fi

# ── ③ 产物里的编译后 XML ────────────────────────────────────────────────────
# 属性资源 id 不写死：平台版本间会漂（本题 aapt2@34 上 canPerformGestures=0x0101050d），
# 名字才是跨版本不变量；写死 id 会让判据自己误红（本批第一跑就踩了这一次）。
if [ -f "$APK" ]; then
    if [ ! -x "$AAPT2" ]; then
        red "③ 有 APK 但找不到 aapt2（$AAPT2），编译后 XML 未验"
    elif "$AAPT2" dump xmltree --file res/xml/remote_a11y_config.xml "$APK" 2>/dev/null \
            | grep -Eq 'canPerformGestures\(0x[0-9a-f]+\)=true'; then
        ok "③ 产物 $APK 的编译后 XML 含 canPerformGestures=true"
    else
        red "③ 产物 $APK 的编译后 XML 没有 canPerformGestures=true（源码改了没重打包？）"
    fi

    # 36a（38 批新增）：名字匹配 + 资源 id 任意十六进制，不写死 id ——
    # 36 批把 canPerformGestures 的 id 写死成 0x0101052c 曾把新件误判为红。
    if [ -x "$AAPT2" ]; then
        if "$AAPT2" dump xmltree --file res/xml/remote_a11y_config.xml "$APK" 2>/dev/null \
                | grep -Eq 'canRetrieveWindowContent\(0x[0-9a-f]+\)=true'; then
            ok "36a 产物 $APK 的编译后 XML 含 canRetrieveWindowContent=true"
        else
            red "36a 产物 $APK 的编译后 XML 没有 canRetrieveWindowContent=true"
        fi
    fi
else
    echo "  33a SKIP  ③ 未给 APK（$APK 不存在）—— 出件时必须带 APK 复跑本条"
fi

[ "$fail" -eq 0 ] || { echo "JUDGEMENT: 33A FAIL"; exit 1; }
echo "JUDGEMENT: 33A PASS"
