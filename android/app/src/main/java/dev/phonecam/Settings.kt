package dev.phonecam

import android.content.Context

class Settings(ctx: Context) {
    private val p = ctx.getSharedPreferences("phonecam_settings", Context.MODE_PRIVATE)

    var cameraId: String = p.getString("cameraId", "") ?: ""
    var width: Int = p.getInt("width", 1280)
    var height: Int = p.getInt("height", 720)
    var fps: Int = p.getInt("fps", 30)
    var jpegQuality: Int = p.getInt("jpegQuality", 85)
    var port: Int = p.getInt("port", 47470)
    var mirror: Boolean = p.getBoolean("mirror", false)
    var autoMirrorFront: Boolean = p.getBoolean("autoMirrorFront", true)
    var orientationMode: Int = p.getInt("orientationMode", ORIENT_AUTO) // 0=Auto, 1=Landscape, 2=Portrait

    fun save() {
        p.edit()
            .putString("cameraId", cameraId)
            .putInt("width", width)
            .putInt("height", height)
            .putInt("fps", fps)
            .putInt("jpegQuality", jpegQuality)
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
    }
}
