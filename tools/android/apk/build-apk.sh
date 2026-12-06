#!/bin/bash
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
#
# 中文：ReadPico 推送 APK 的手动构建脚本（不需要 Gradle/Android Studio）。
# 依赖：JDK（>=8）+ Android SDK（platforms;android-34 + build-tools;34.0.0）。
# 产物：ReadPicoPush.apk（debug 签名，可直接侧载安装）。
#
# 流程：javac(Java8) -> PushProto 宿主机对表测试 -> d8 -> aapt2 package ->
#       aapt2 add dex -> zipalign -> apksigner sign -> badging/verify。
set -e

HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="${ANDROID_HOME:-/opt/android-sdk}"
BT="$SDK/build-tools/34.0.0"
AJ="$SDK/platforms/android-34/android.jar"
APK="$HERE/ReadPicoPush.apk"
KEYSTORE="$HERE/debug.keystore"

[ -x "$BT/apksigner" ] || { echo "缺少 $BT（build-tools 34.0.0）"; exit 1; }
[ -f "$AJ" ] || { echo "缺少 $AJ（platforms;android-34）"; exit 1; }

echo "== 1/7 编译（Java 8，对表 android.jar）"
rm -rf "$HERE/build"
mkdir -p "$HERE/build/obj" "$HERE/build/apk" "$HERE/build/test"
javac --release 8 -encoding UTF-8 -nowarn \
    -classpath "$AJ" -sourcepath "$HERE/src" -d "$HERE/build/obj" \
    "$HERE/src/dev/readpico/push/PushProto.java" \
    "$HERE/src/dev/readpico/push/AiClient.java" \
    "$HERE/src/dev/readpico/push/CompanionReqGuard.java" \
    "$HERE/src/dev/readpico/push/UpdateChecker.java" \
    "$HERE/src/dev/readpico/push/AiKeepAlive.java" \
    "$HERE/src/dev/readpico/push/ListenKeepAliveService.java" \
    "$HERE/src/dev/readpico/push/TtsReassembler.java" \
    "$HERE/src/dev/readpico/push/SceneReassembler.java" \
    "$HERE/src/dev/readpico/push/TtsKeepAliveService.java" \
    "$HERE/src/dev/readpico/push/TtsSpeaker.java" \
    "$HERE/src/dev/readpico/push/RemoteMediaBridge.java" \
    "$HERE/src/dev/readpico/push/RemoteGestureService.java" \
    "$HERE/src/dev/readpico/push/RemoteGestureHolder.java" \
    "$HERE/src/dev/readpico/push/RemoteEventRouter.java" \
    "$HERE/src/dev/readpico/push/RemoteAndroidSink.java" \
    "$HERE/src/dev/readpico/push/RemoteControlPanel.java" \
    "$HERE/src/dev/readpico/push/RemoteNodeScan.java" \
    "$HERE/src/dev/readpico/push/RemoteNodeProbe.java" \
    "$HERE/src/dev/readpico/push/RemoteGridNavigator.java" \
    "$HERE/src/dev/readpico/push/RemoteGridConfirm.java" \
    "$HERE/src/dev/readpico/push/RemoteGridSession.java" \
    "$HERE/src/dev/readpico/push/RemoteCursor.java" \
    "$HERE/src/dev/readpico/push/RemoteScreenMetrics.java" \
    "$HERE/src/dev/readpico/push/RemoteOverlayGovernor.java" \
    "$HERE/src/dev/readpico/push/RemoteFullscreen.java" \
    "$HERE/src/dev/readpico/push/RemoteMouseSession.java" \
    "$HERE/src/dev/readpico/push/MainActivity.java" \
    $(find "$HERE/src/com/cere/readpico/wallpaper" -name '*.java')

echo "== 2/7 宿主机对表测试（对表 push_pico.py）"
python3 "$HERE/test/gen-vectors.py"
javac --release 8 -encoding UTF-8 -nowarn \
    -cp "$HERE/build/obj" -d "$HERE/build/test" "$HERE/test/PushProtoTest.java"
cp "$HERE/test/vectors.txt" "$HERE/build/test/"
java -cp "$HERE/build/test:$HERE/build/obj" PushProtoTest

echo "== 2b/7 AiClient 宿主测试（纯逻辑，不发网络请求）"
javac --release 8 -encoding UTF-8 -nowarn \
    -cp "$HERE/build/obj" -d "$HERE/build/test" "$HERE/test/AiClientTest.java"
java -cp "$HERE/build/test:$HERE/build/obj" dev.readpico.push.AiClientTest

echo "== 2c/7 AiKeepAlive 宿主测试（保活四态 + 事件驱动重试，纯逻辑）"
javac --release 8 -encoding UTF-8 -nowarn \
    -cp "$HERE/build/obj" -d "$HERE/build/test" "$HERE/test/AiKeepAliveTest.java"
java -cp "$HERE/build/test:$HERE/build/obj" dev.readpico.push.AiKeepAliveTest

echo "== 2d/7 TtsReassembler 宿主测试（0x19 页文本重组，纯逻辑，零 android 依赖）"
javac --release 8 -encoding UTF-8 -nowarn \
    -cp "$HERE/build/obj" -d "$HERE/build/test" "$HERE/test/TtsReassemblerTest.java"
java -cp "$HERE/build/test:$HERE/build/obj" dev.readpico.push.TtsReassemblerTest

echo "== 2e/7 CompanionReqGuard 守卫测试（步 4 A1/A3/A4 页号错位修复，纯逻辑，零 android 依赖）"
javac --release 8 -encoding UTF-8 -nowarn \
    -cp "$HERE/build/obj" -d "$HERE/build/test" "$HERE/test/CompanionReqGuardTest.java"
java -cp "$HERE/build/test:$HERE/build/obj" dev.readpico.push.CompanionReqGuardTest

echo "== 2f/7 UpdateChecker 更新检测测试（步 5 最小集 + 失败口径，纯逻辑，零 android 依赖）"
javac --release 8 -encoding UTF-8 -nowarn \
    -cp "$HERE/build/obj" -d "$HERE/build/test" "$HERE/test/UpdateCheckerTest.java"
java -cp "$HERE/build/test:$HERE/build/obj" dev.readpico.push.UpdateCheckerTest

echo "== 2g/7 壁纸纯逻辑测试（32批：分流四态/失败分类/量化/PNG格式，纯逻辑，零 android 依赖）"
javac --release 8 -encoding UTF-8 -nowarn \
    -cp "$HERE/build/obj" -d "$HERE/build/test" "$HERE/test/WallpaperLogicTest.java"
java -cp "$HERE/build/test:$HERE/build/obj" dev.readpico.push.WallpaperLogicTest

echo "== 2h/7 遥控纯逻辑测试（000-43 .32：协议编解码/分派/降级/断连/满档样本，零 android 依赖）"
javac --release 8 -encoding UTF-8 -nowarn \
    -cp "$HERE/build/obj" -d "$HERE/build/test" "$HERE/test/RemoteControlTest.java"
java -cp "$HERE/build/test:$HERE/build/obj" dev.readpico.push.RemoteControlTest

echo "== 2i/7 壁纸编码器参数化测试（000-39A：RenderSpec/palette PNG/规格分派/ACK/CAPS/满档体积，零 android 依赖）"
javac --release 8 -encoding UTF-8 -nowarn \
    -cp "$HERE/build/obj" -d "$HERE/build/test" "$HERE/test/RenderSpecTest.java"
java -cp "$HERE/build/test:$HERE/build/obj" dev.readpico.push.RenderSpecTest

echo "== 2j/7 节点扫描纯逻辑测试（38 批 36c：null 根/WebView/零尺寸/超深树 + 规范化与上限，零 android 依赖）"
javac --release 8 -encoding UTF-8 -nowarn \
    -cp "$HERE/build/obj" -d "$HERE/build/test" "$HERE/test/RemoteNodeScanTest.java"
java -cp "$HERE/build/test:$HERE/build/obj" dev.readpico.push.RemoteNodeScanTest

echo "== 2k/7 网格导航纯逻辑测试（39 批 37d/37e/37f：确认返回值/失效重试/四向移动/降级判定，零 android 依赖）"
javac --release 8 -encoding UTF-8 -nowarn \
    -cp "$HERE/build/obj" -d "$HERE/build/test" "$HERE/test/RemoteGridTest.java"
java -cp "$HERE/build/test:$HERE/build/obj" dev.readpico.push.RemoteGridTest

echo "== 3/7 d8 -> classes.dex"
"$BT/d8" --release --min-api 26 --lib "$AJ" \
    --output "$HERE/build/apk" \
    $(find "$HERE/build/obj" -name '*.class')

echo "== 4/7 aapt 打包资源与清单（aapt 1.x：package + add 一步链路）"
"$BT/aapt" package -f \
    -M "$HERE/AndroidManifest.xml" \
    -S "$HERE/res" \
    -I "$AJ" \
    -F "$HERE/build/apk/base.apk"

echo "== 5/7 装入 dex 并对齐"
(cd "$HERE/build/apk" && "$BT/aapt" add base.apk classes.dex)
"$BT/zipalign" -p -f 4 "$HERE/build/apk/base.apk" "$HERE/build/apk/aligned.apk"

echo "== 6/7 签名（debug keystore，首次自动生成）"
if [ ! -f "$KEYSTORE" ]; then
    keytool -genkeypair -keystore "$KEYSTORE" -alias androiddebugkey \
        -keyalg RSA -keysize 2048 -validity 10000 \
        -storepass android -keypass android \
        -dname "CN=Android Debug,O=Android,C=US" >/dev/null 2>&1
fi
"$BT/apksigner" sign --ks "$KEYSTORE" --ks-key-alias androiddebugkey \
    --ks-pass pass:android --key-pass pass:android \
    --out "$APK" "$HERE/build/apk/aligned.apk"

echo "== 7/7 校验产物"
"$BT/apksigner" verify --print-certs "$APK" | head -2
"$BT/aapt" dump badging "$APK" | grep -E 'package|application-label|sdkVersion|targetSdk'
ls -la "$APK"
sha256sum "$APK"

echo "== 7b/7 组 33a + 36a 配置牙（出件必须带 APK 复跑：两条能力位都在编译后 XML 里）"
bash "$HERE/../../check_36a11y_gesture.sh" "$APK"

echo "== 7c/7 组 36b/36d/36e 结构牙（配置随改 / 悬浮框生命周期 / 面板按钮文案）"
python3 "$HERE/../../check_38_gridprobe.py"

# 7d/8 43 批发布收口挂账牙（40i / show 重入守卫 / fw_tag[127] / exit $rc / 版本 61）：
# 填补 39 批网格结构牙（37c/37f/37g/37h/37i）随 41 批网格下线后的空号。
# 网格旧判据由 check_41_mousefocus.py 的 39a/39h 接管（旧牙文件保留供历史复跑，不进链）。
echo "== 7d/8 组 43 挂账结构牙（40i / show 守卫 / fw_tag / exit rc / 版本）"
python3 "$HERE/../../check_43_release.py"

echo "== 7e/8 组 40a..40f 结构牙（测量先行 / 两行副字 / 步长自适应 / 作废登记）"
python3 "$HERE/../../check_42_uilayout.py"

echo "== 7f/8 组 39a..39h 结构牙（二态 / 抹底 / 九键 / toggle rc / 体感翻页 / 光标可见性）"
python3 "$HERE/../../check_41_mousefocus.py"

echo "== 7g/8 版本一致性牙（Manifest ↔ UpdateChecker 兜底 ↔ PackageManager 读口）"
python3 "$HERE/../../check_version_alignment.py"

echo "== 7h/8 发布页版本一致性牙（页面渲染 vs APK/FW 产物真相源，发布硬门）"
python3 "$HERE/../../check_release_page.py"

echo "BUILD_OK: $APK"
