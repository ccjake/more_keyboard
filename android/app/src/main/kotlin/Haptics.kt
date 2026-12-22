package io.github.ccjake.morekeyboard

import android.content.Context
import android.media.AudioAttributes
import android.os.Build
import android.os.VibrationAttributes
import android.os.VibrationEffect
import android.os.Vibrator

/** The short vibration of a key; [strength] 0 is off, 100 the strongest. */
class Haptics(context: Context) {
    private val vibrator = context.getSystemService(Vibrator::class.java)
    var strength = 0

    fun tick() {
        val effect = effect(strength, vibrator?.hasAmplitudeControl() == true) ?: return
        val device = vibrator ?: return
        if (!device.hasVibrator()) return
        if (Build.VERSION.SDK_INT >= 33) {
            device.vibrate(effect, VibrationAttributes.createForUsage(VibrationAttributes.USAGE_TOUCH))
        } else {
            @Suppress("DEPRECATION")
            device.vibrate(
                effect,
                AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ASSISTANCE_SONIFICATION).build(),
            )
        }
    }

    companion object {
        /** Motors without strength control only get a longer or shorter pulse. */
        fun millis(strength: Int, amplitudeControl: Boolean): Long =
            if (amplitudeControl) 12L + strength / 10 else 8L + strength * 32L / 100

        fun amplitude(strength: Int): Int = (25 + strength * 230 / 100).coerceIn(1, 255)

        private fun effect(strength: Int, amplitudeControl: Boolean): VibrationEffect? {
            if (strength <= 0) return null
            val amplitude = if (amplitudeControl) amplitude(strength) else VibrationEffect.DEFAULT_AMPLITUDE
            return VibrationEffect.createOneShot(millis(strength, amplitudeControl), amplitude)
        }
    }
}
