package com.nuvio.tv.core.player.firetvfel

import android.os.Build
import android.util.Log
import com.nuvio.tv.BuildConfig
import java.nio.ByteBuffer

/**
 * JNI facade for libfiretvfel.so (app/src/main/cpp/firetvfel): native Dolby Vision Profile 7 FEL and MEL on
 * the Fire TV Cube 3 (Gazelle, `AFTGAZL`).
 *
 * The Cube's Dolby Vision decoder has no enhancement-layer input of its own. With the Fire TV AV Magisk module
 * installed (its shared /dev/dvfel interface), dvfelplay splits each access unit: the base layer and the original
 * Profile 7 RPU go to the platform Dolby Vision MediaCodec, the enhancement layer goes to a second hardware
 * decoder, and the module composes both. Nothing is converted to Profile 8.1. See [FireTvFelCodecAdapterFactory]
 * for how it hooks into ExoPlayer.
 *
 * Only usable on the Cube with the module active; everywhere else [available] is false and nothing changes.
 */
object FireTvFel {
    private const val TAG = "FireTvFel"
    const val CUBE_MODEL = "AFTGAZL"

    private val loaded: Boolean =
        BuildConfig.FIRETV_FEL_NATIVE_ENABLED &&
            Build.MODEL == CUBE_MODEL &&
            runCatching { System.loadLibrary("firetvfel") }
                .onFailure { Log.w(TAG, "libfiretvfel not loaded: ${it.message}") }
                .isSuccess

    /**
     * True while a FEL session (not MEL) is open and composing the enhancement layer. Read by the stats overlay so
     * "RPU + BL + EL" is only claimed when the hardware path is actually running.
     */
    /** 0 not known yet, 1 MEL, 2 FEL (dvfelplay's classification of the open session). */
    @Volatile
    var elType: Int = 0
        internal set

    /**
     * RPU levels sampled at the decoder input: [cm, srcMinPq, srcMaxPq, l1Min, l1Max, l1Avg, l5L, l5R, l5T, l5B,
     * l6MinX10000, l6MaxNits, l6Cll, l6Fall]; metadata blocks that are absent read as negative numbers.
     */
    @Volatile
    var latestLevels: IntArray? = null
        internal set

    /** [android.os.SystemClock.elapsedRealtime] of the access unit that produced [latestLevels]. */
    @Volatile
    var latestLevelsAtMs: Long = 0L
        internal set

    /** The stats overlay asks for a fresh sample; the next access unit fills [latestLevels]. */
    @Volatile
    var levelsRequested: Boolean = false

    @Volatile
    var felSessionActive: Boolean = false
        internal set

    /** The library is loaded and the module's /dev/dvfel interface is ready (checked on every call). */
    fun available(): Boolean = loaded && runCatching { nativeAvailable() }.getOrDefault(false)

    /**
     * Leaves the end-of-sequence NAL units of a seamless-branching join out of the base layer, so the Dolby Vision core
     * does not switch to HDR and back there (a few seconds of black). On by default; applies to sessions opened afterwards.
     */
    fun setSeamlessBranchingFix(enabled: Boolean) {
        if (!loaded) return
        runCatching { nativeSetDropEos(enabled) }
            .onFailure { Log.w(TAG, "seamless branching fix not applied: ${it.message}") }
    }

    external fun nativeAvailable(): Boolean

    external fun nativeSetDropEos(enabled: Boolean)

    external fun nativeSetThreadNice(nice: Int)

    external fun nativeCreate(width: Int, height: Int): Long

    /** Filters one access unit in place; returns the new size. Throws [IllegalStateException] on a bad stream. */
    /** [levels]: optional 14-int snapshot of the RPU display-management levels (see [latestLevels]). */
    external fun nativePrepare(handle: Long, data: ByteBuffer, offset: Int, size: Int, levels: IntArray?): Int

    external fun nativeIsFel(handle: Long): Boolean

    /** Returns the enhancement-layer type once known: 2 FEL, 1 MEL, 0 not yet. */
    external fun nativeCommit(handle: Long, pts: Long): Int

    external fun nativeFlush(handle: Long)

    external fun nativeClose(handle: Long)
}
