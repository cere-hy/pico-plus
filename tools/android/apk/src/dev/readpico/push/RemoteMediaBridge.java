/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：000-43 批 `.32` 遥控件 —— 媒体控制 Android 适配壳。
 *
 * 这是薄适配层：把纯逻辑分派器给出的 Action 翻译成系统媒体控制。经
 * AudioManager.dispatchMediaKeyEvent 发出媒体键事件，由 Android 系统路由到当前
 * 活跃的 MediaSession（这是第三方 App 控制媒体会话的标准通道，无需系统签名权限）；
 * 音量走 adjustStreamVolume。媒体通道能力探测只判 AudioManager 是否可取——它天然
 * 可用，与无障碍服务授权无关（两通道独立要求）。
 *
 * 本类依赖 android.jar，宿主机不加载；纯逻辑判定全在 RemoteDispatcher 里、已被
 * RemoteControlTest 覆盖。本类不含任何业务判定，只做「动作 → 系统 API」翻译。
 *
 * English: Android adapter for remote media control. Translates dispatcher actions
 * into media key events routed by the system to the active MediaSession.
 */
package dev.readpico.push;

import android.content.Context;
import android.media.AudioManager;
import android.media.session.MediaController;
import android.media.session.MediaSessionManager;
import android.media.session.PlaybackState;
import android.util.Log;
import android.view.KeyEvent;

import com.cere.readpico.wallpaper.RemoteDispatcher;

public final class RemoteMediaBridge {
    private static final String TAG = "RemoteMedia";
    private final Context ctx;
    private final AudioManager am;

    public RemoteMediaBridge(Context c) {
        ctx = c;
        am = (AudioManager) c.getSystemService(Context.AUDIO_SERVICE);
    }

    /** 媒体通道能力：AudioManager 可取即可用（与无障碍授权无关）。 */
    public boolean isCapable() {
        return am != null;
    }

    /** 执行一个动作，返回是否确实发出。未知/非媒体动作返回 false。 */
    public boolean perform(RemoteDispatcher.Action action) {
        if (am == null || action == null) return false;
        switch (action) {
            case PLAY:      return key(KeyEvent.KEYCODE_MEDIA_PLAY);
            case PAUSE:     return key(KeyEvent.KEYCODE_MEDIA_PAUSE);
            case PREV:      return key(KeyEvent.KEYCODE_MEDIA_PREVIOUS);
            case NEXT:      return key(KeyEvent.KEYCODE_MEDIA_NEXT);
            case VOL_UP:    return volume(AudioManager.ADJUST_RAISE);
            case VOL_DOWN:  return volume(AudioManager.ADJUST_LOWER);
            // 40 批：网格/鼠标态长按 VOL 的媒体覆盖——语义与普通音量相同，单列
            // 动作是为了让投递壳知道「这帧不该撤会话」。
            case VOL_UP_HOLD:   return volume(AudioManager.ADJUST_RAISE);
            case VOL_DOWN_HOLD: return volume(AudioManager.ADJUST_LOWER);
            // 41 批：鼠标态 PLAY 键 = 播放/暂停 toggle。先查活跃 MediaSession 的
            // PlaybackState 决定发 PLAY 还是 PAUSE；查不到（无通知监听权限）退回
            // 系统 PLAY_PAUSE 键。两条路都把结果 boolean 写进日志（39d）。
            case TOGGLE:        return toggle();
            default:        return false;
        }
    }

    private boolean key(int code) {
        long now = android.os.SystemClock.uptimeMillis();
        am.dispatchMediaKeyEvent(new KeyEvent(now, now, KeyEvent.ACTION_DOWN, code, 0));
        am.dispatchMediaKeyEvent(new KeyEvent(now, now, KeyEvent.ACTION_UP, code, 0));
        return true;
    }

    /**
     * 播放/暂停 toggle：playing → PAUSE，否则 → PLAY。
     * `getActiveSessions` 需要通知监听/MEDIA_CONTENT_CONTROL 权限，普通侧载拿不到时
     * 抛 SecurityException——此时退回 KEYCODE_MEDIA_PLAY_PAUSE，由系统自己反转。
     */
    private boolean toggle() {
        boolean playing = false;
        boolean known = false;
        try {
            MediaSessionManager msm =
                    (MediaSessionManager) ctx.getSystemService(Context.MEDIA_SESSION_SERVICE);
            if (msm != null) {
                java.util.List<MediaController> list = msm.getActiveSessions(null);
                if (list != null && !list.isEmpty()) {
                    PlaybackState st = list.get(0).getPlaybackState();
                    if (st != null) {
                        playing = st.getState() == PlaybackState.STATE_PLAYING;
                        known = true;
                    }
                }
            }
        } catch (Throwable t) {
            // 无通知监听授权：不当作失败，退回系统级 PLAY_PAUSE。
        }
        if (known) {
            final boolean rc = key(playing ? KeyEvent.KEYCODE_MEDIA_PAUSE
                                           : KeyEvent.KEYCODE_MEDIA_PLAY);
            Log.i(TAG, "TOGGLE " + (playing ? "playing->pause" : "paused->play") + " rc=" + rc);
            return rc;
        }
        final boolean rc = key(KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE);
        Log.i(TAG, "TOGGLE fallback playpause rc=" + rc);
        return rc;
    }

    private boolean volume(int dir) {
        am.adjustStreamVolume(AudioManager.STREAM_MUSIC, dir, AudioManager.FLAG_SHOW_UI);
        return true;
    }
}
