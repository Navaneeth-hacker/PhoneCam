package dev.phonecam

import android.content.Context
import android.hardware.camera2.CaptureRequest

class Settings(ctx: Context) {
    private val p = ctx.getSharedPreferences("phonecam_settings", Context.MODE_PRIVATE)

    var cameraId: String = p.getString("cameraId", "") ?: ""
    var width: Int = p.getInt("width", 1920)
    var height: Int = p.getInt("height", 1080)
    var fps: Int = p.getInt("fps", 30)
    var codec: String = p.getString("codec", CODEC_H264) ?: CODEC_H264
    var bitrateMbps: Int = p.getInt("bitrateMbps", 25)
    var jpegQuality: Int = p.getInt("jpegQuality", 92)
    var stabilization: Boolean = p.getBoolean("stabilization", true)
    var lockConstantFps: Boolean = p.getBoolean("lockConstantFps", false)
    var awbMode: Int = p.getInt("awbMode", CaptureRequest.CONTROL_AWB_MODE_AUTO)
    var port: Int = p.getInt("port", 47470)
    var mirror: Boolean = p.getBoolean("mirror", false)
    var autoMirrorFront: Boolean = p.getBoolean("autoMirrorFront", true)
    var orientationMode: Int = p.getInt("orientationMode", ORIENT_AUTO)

    fun save() {
        p.edit()
            .putString("cameraId", cameraId)
            .putInt("width", width)
            .putInt("height", height)
            .putInt("fps", fps)
            .putString("codec", codec)
            .putInt("bitrateMbps", bitrateMbps)
            .putInt("jpegQuality", jpegQuality)
            .putBoolean("stabilization", stabilization)
            .putBoolean("lockConstantFps", lockConstantFps)
            .putInt("awbMode", awbMode)
            .putInt("port", port)
            .putBoolean("mirror", mirror)
            .putBoolean("autoMirrorFront", autoMirrorFront)
            .putInt("orientationMode", orientationMode)
            .apply()
    }

    companion object {
        const val ORIENT_AUTO = 0
        const val ORIENT_LANDSCAPE = 1
        const val ORIENT_PORTRAIT = 2

        const val CODEC_H264 = "h264"
        const val CODEC_MJPEG = "mjpeg"
    }
}
