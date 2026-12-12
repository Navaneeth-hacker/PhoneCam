package dev.phonecam

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.ImageFormat
import android.graphics.Matrix
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.SurfaceTexture
import android.graphics.YuvImage
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.hardware.camera2.params.MeteringRectangle
import android.hardware.camera2.params.OutputConfiguration
import android.hardware.camera2.params.SessionConfiguration
import android.media.Image
import android.media.ImageReader
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.util.Range
import android.util.Size
import android.view.Surface
import android.view.TextureView
import java.io.ByteArrayOutputStream
import java.util.concurrent.Executors
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

data class CameraInfoItem(
    val id: String,
    val label: String,
    val isFront: Boolean,
    val sensorOrientation: Int,
    val hasFlash: Boolean,
    val maxZoom: Float,
    val evMin: Int,
    val evMax: Int,
)

class CameraController(
    private val ctx: Context,
    private val settings: Settings,
    private val onFrame: (jpeg: ByteArray, length: Int, w: Int, h: Int, rotDeg: Int, mirror: Boolean) -> Unit,
    private val onStateChanged: () -> Unit,
) {
    private val mgr = ctx.getSystemService(CameraManager::class.java)
    private val thread = HandlerThread("PhoneCam-Camera2").apply { start() }
    private val handler = Handler(thread.looper)
    private val executor = Executors.newSingleThreadExecutor()

    val cameras: List<CameraInfoItem> = enumerateCameras()
    var activeInfo: CameraInfoItem = pickInitialCamera()
        private set

    private var cameraDevice: CameraDevice? = null
    private var session: CameraCaptureSession? = null
    private var previewBuilder: CaptureRequest.Builder? = null
    private var imageReader: ImageReader? = null
    private var previewSurface: Surface? = null
    private var textureView: TextureView? = null

    var displayRotation: Int = Surface.ROTATION_0
    var activeSize: Size = Size(settings.width, settings.height)
        private set
    var torchOn: Boolean = false
        private set
    var zoomRatio: Float = 1.0f
        private set
    var evIndex: Int = 0
        private set
    var aeLocked: Boolean = false
        private set
    @Volatile
    var actualFps: Int = 0
        private set

    private var fpsCount = 0
    private var fpsWindowStartMs = System.currentTimeMillis()
    private var opened = false

    // Reusable buffers to minimize GC pressure while streaming.
    private var nv21Buf = ByteArray(0)
    private val jpegOut = ByteArrayOutputStream(256 * 1024)
    private var activeArray: Rect? = null
    private var zoomRange: Range<Float>? = null

    private fun enumerateCameras(): List<CameraInfoItem> {
        val list = mutableListOf<CameraInfoItem>()
        var backIdx = 0
        var frontIdx = 0
        for (id in mgr.cameraIdList) {
            val ch = mgr.getCameraCharacteristics(id)
            val caps = ch.get(CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES)
            if (caps != null && caps.contains(CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES_LOGICAL_MULTI_CAMERA)) {
                // Keep logical camera, skip nothing unless duplicated
            }
            val facing = ch.get(CameraCharacteristics.LENS_FACING) ?: CameraCharacteristics.LENS_FACING_BACK
            val isFront = facing == CameraCharacteristics.LENS_FACING_FRONT
            val orient = ch.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 90
            val flash = ch.get(CameraCharacteristics.FLASH_INFO_AVAILABLE) == true
            val maxZ = if (Build.VERSION.SDK_INT >= 30) {
                ch.get(CameraCharacteristics.CONTROL_ZOOM_RATIO_RANGE)?.upper ?: 4f
            } else {
                ch.get(CameraCharacteristics.SCALER_AVAILABLE_MAX_DIGITAL_ZOOM) ?: 4f
            }
            val evRange = ch.get(CameraCharacteristics.CONTROL_AE_COMPENSATION_RANGE)
            val focal = ch.get(CameraCharacteristics.LENS_INFO_AVAILABLE_FOCAL_LENGTHS)?.firstOrNull()
            val suffix = focal?.let { " (${"%.1f".format(it)}mm)" } ?: ""
            val label = if (isFront) {
                frontIdx++
                if (frontIdx == 1) "Front$suffix" else "Front $frontIdx$suffix"
            } else {
                backIdx++
                if (backIdx == 1) "Back$suffix" else "Back $backIdx$suffix"
            }
            list += CameraInfoItem(
                id = id,
                label = label,
                isFront = isFront,
                sensorOrientation = orient,
                hasFlash = flash,
                maxZoom = max(1f, maxZ),
                evMin = evRange?.lower ?: 0,
                evMax = evRange?.upper ?: 0,
            )
        }
        return list
    }

    private fun pickInitialCamera(): CameraInfoItem {
        if (cameras.isEmpty()) throw IllegalStateException("No camera found on device")
        return cameras.firstOrNull { it.id == settings.cameraId }
            ?: cameras.firstOrNull { !it.isFront }
            ?: cameras.first()
    }

    fun attachPreview(tv: TextureView) {
        textureView = tv
        if (tv.isAvailable) {
            start()
        }
    }

    fun start() {
        handler.post {
            if (opened) return@post
            openCameraInternal()
        }
    }

    fun stop() {
        handler.post {
            closeInternal()
        }
    }

    fun release() {
        handler.post {
            closeInternal()
            thread.quitSafely()
        }
        executor.shutdown()
    }

    fun switchCamera(targetId: String? = null) {
        handler.post {
            if (cameras.isEmpty()) return@post
            val next = if (targetId != null) {
                cameras.firstOrNull { it.id == targetId } ?: activeInfo
            } else {
                // Toggle cleanly between primary back and primary front, or cycle if >2.
                val curIdx = cameras.indexOfFirst { it.id == activeInfo.id }.coerceAtLeast(0)
                cameras[(curIdx + 1) % cameras.size]
            }
            if (next.id == activeInfo.id && opened) return@post
            activeInfo = next
            settings.cameraId = next.id
            settings.save()
            torchOn = false
            zoomRatio = 1.0f
            evIndex = 0
            aeLocked = false
            closeInternal()
            openCameraInternal()
            onStateChanged()
        }
    }

    fun setResolution(w: Int, h: Int, fps: Int = settings.fps) {
        handler.post {
            settings.width = w
            settings.height = h
            settings.fps = fps
            settings.save()
            closeInternal()
            openCameraInternal()
            onStateChanged()
        }
    }

    fun setTorch(on: Boolean) {
        handler.post {
            if (!activeInfo.hasFlash) return@post
            torchOn = on
            applyControlParams()
            onStateChanged()
        }
    }

    fun setZoom(ratio: Float) {
        handler.post {
            zoomRatio = ratio.coerceIn(1.0f, activeInfo.maxZoom)
            applyControlParams()
            onStateChanged()
        }
    }

    fun setExposure(ev: Int) {
        handler.post {
            evIndex = ev.coerceIn(activeInfo.evMin, activeInfo.evMax)
            applyControlParams()
            onStateChanged()
        }
    }

    fun setAeLock(locked: Boolean) {
        handler.post {
            aeLocked = locked
            applyControlParams()
            onStateChanged()
        }
    }

    fun focusAt(normX: Float, normY: Float) {
        handler.post {
            val b = previewBuilder ?: return@post
            val s = session ?: return@post
            val rect = activeArray ?: return@post
            val nx = normX.coerceIn(0f, 1f)
            val ny = normY.coerceIn(0f, 1f)
            val boxW = (rect.width() * 0.14f).toInt().coerceAtLeast(40)
            val boxH = (rect.height() * 0.14f).toInt().coerceAtLeast(40)
            val cx = rect.left + (nx * rect.width()).toInt()
            val cy = rect.top + (ny * rect.height()).toInt()
            val r = Rect(
                (cx - boxW / 2).coerceIn(rect.left, rect.right - boxW),
                (cy - boxH / 2).coerceIn(rect.top, rect.bottom - boxH),
                (cx + boxW / 2).coerceIn(rect.left + boxW, rect.right),
                (cy + boxH / 2).coerceIn(rect.top + boxH, rect.bottom),
            )
            val mr = arrayOf(MeteringRectangle(r, MeteringRectangle.METERING_WEIGHT_MAX - 1))
            b.set(CaptureRequest.CONTROL_AF_REGIONS, mr)
            b.set(CaptureRequest.CONTROL_AE_REGIONS, mr)
            b.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_AUTO)
            b.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_START)
            try {
                s.capture(b.build(), null, handler)
                b.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_IDLE)
                b.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO)
                s.setRepeatingRequest(b.build(), null, handler)
            } catch (_: Exception) {
            }
        }
    }

    fun effectiveMirror(): Boolean =
        if (activeInfo.isFront && settings.autoMirrorFront) !settings.mirror else settings.mirror

    fun effectiveRotationDegrees(): Int {
        val displayDeg = when (settings.orientationMode) {
            Settings.ORIENT_LANDSCAPE -> 90
            Settings.ORIENT_PORTRAIT -> 0
            else -> when (displayRotation) {
                Surface.ROTATION_90 -> 90
                Surface.ROTATION_180 -> 180
                Surface.ROTATION_270 -> 270
                else -> 0
            }
        }
        return if (activeInfo.isFront) {
            (activeInfo.sensorOrientation + displayDeg) % 360
        } else {
            (activeInfo.sensorOrientation - displayDeg + 360) % 360
        }
    }

    fun updatePreviewTransform(tv: TextureView) {
        val vw = tv.width.toFloat()
        val vh = tv.height.toFloat()
        if (vw <= 0f || vh <= 0f) return

        val bufW = activeSize.width.toFloat()
        val bufH = activeSize.height.toFloat()
        val rotDeg = when (displayRotation) {
            Surface.ROTATION_90 -> 90
            Surface.ROTATION_180 -> 180
            Surface.ROTATION_270 -> 270
            else -> 0
        }

        val matrix = Matrix()
        val viewRect = RectF(0f, 0f, vw, vh)
        val bufRect = RectF(0f, 0f, bufH, bufW)
        val centerX = viewRect.centerX()
        val centerY = viewRect.centerY()

        if (rotDeg == 90 || rotDeg == 270) {
            bufRect.offset(centerX - bufRect.centerX(), centerY - bufRect.centerY())
            matrix.setRectToRect(viewRect, bufRect, Matrix.ScaleToFit.FILL)
            val scale = max(vh / bufH, vw / bufW)
            matrix.postScale(scale, scale, centerX, centerY)
            matrix.postRotate((90 * (rotDeg / 90 - 2)).toFloat(), centerX, centerY)
        } else {
            // Portrait (0 or 180): TextureView implicitly maps sensor landscape into portrait view.
            val targetAspect = bufH / bufW
            val viewAspect = vw / vh
            val sx = if (viewAspect > targetAspect) 1f else (vh * targetAspect) / vw
            val sy = if (viewAspect > targetAspect) (vw / targetAspect) / vh else 1f
            matrix.setScale(sx, sy, centerX, centerY)
            if (rotDeg == 180) matrix.postRotate(180f, centerX, centerY)
        }

        if (settings.mirror && !activeInfo.isFront) {
            matrix.postScale(-1f, 1f, centerX, centerY)
        } else if (!settings.mirror && !settings.autoMirrorFront && activeInfo.isFront) {
            matrix.postScale(-1f, 1f, centerX, centerY)
        }
        tv.setTransform(matrix)
    }

    @SuppressLint("MissingPermission")
    private fun openCameraInternal() {
        val tv = textureView
        if (tv == null || !tv.isAvailable) return
        val st = tv.surfaceTexture ?: return

        try {
            val ch = mgr.getCameraCharacteristics(activeInfo.id)
            activeArray = ch.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE)
            if (Build.VERSION.SDK_INT >= 30) {
                zoomRange = ch.get(CameraCharacteristics.CONTROL_ZOOM_RATIO_RANGE)
            }
            val map = ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
            val choices = map?.getOutputSizes(ImageFormat.YUV_420_888) ?: arrayOf(Size(1280, 720))
            activeSize = chooseBestSize(choices, settings.width, settings.height)

            st.setDefaultBufferSize(activeSize.width, activeSize.height)
            previewSurface = Surface(st)

            imageReader = ImageReader.newInstance(activeSize.width, activeSize.height, ImageFormat.YUV_420_888, 3).apply {
                setOnImageAvailableListener({ reader ->
                    val img = reader.acquireLatestImage() ?: return@setOnImageAvailableListener
                    try {
                        processImage(img)
                    } finally {
                        img.close()
                    }
                }, handler)
            }

            opened = true
            mgr.openCamera(activeInfo.id, object : CameraDevice.StateCallback() {
                override fun onOpened(camera: CameraDevice) {
                    cameraDevice = camera
                    createCaptureSession(camera, ch)
                    tv.post { updatePreviewTransform(tv) }
                    onStateChanged()
                }

                override fun onDisconnected(camera: CameraDevice) {
                    camera.close()
                    cameraDevice = null
                    opened = false
                    onStateChanged()
                }

                override fun onError(camera: CameraDevice, error: Int) {
                    camera.close()
                    cameraDevice = null
                    opened = false
                    onStateChanged()
                }
            }, handler)
        } catch (_: Exception) {
            opened = false
        }
    }

    private fun createCaptureSession(camera: CameraDevice, ch: CameraCharacteristics) {
        val ps = previewSurface ?: return
        val ir = imageReader ?: return
        try {
            val builder = camera.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply {
                addTarget(ps)
                addTarget(ir.surface)
                set(CaptureRequest.CONTROL_MODE, CaptureRequest.CONTROL_MODE_AUTO)
                set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO)
                chooseFpsRange(ch, settings.fps)?.let {
                    set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, it)
                }
            }
            previewBuilder = builder
            applyParamsToBuilder(builder)

            val outputs = listOf(OutputConfiguration(ps), OutputConfiguration(ir.surface))
            val cfg = SessionConfiguration(
                SessionConfiguration.SESSION_REGULAR,
                outputs,
                executor,
                object : CameraCaptureSession.StateCallback() {
                    override fun onConfigured(s: CameraCaptureSession) {
                        session = s
                        try {
                            s.setRepeatingRequest(builder.build(), null, handler)
                        } catch (_: Exception) {
                        }
                    }

                    override fun onConfigureFailed(s: CameraCaptureSession) {}
                },
            )
            camera.createCaptureSession(cfg)
        } catch (_: Exception) {
        }
    }

    private fun applyParamsToBuilder(b: CaptureRequest.Builder) {
        if (activeInfo.hasFlash) {
            b.set(
                CaptureRequest.FLASH_MODE,
                if (torchOn) CaptureRequest.FLASH_MODE_TORCH else CaptureRequest.FLASH_MODE_OFF,
            )
        }
        b.set(CaptureRequest.CONTROL_AE_EXPOSURE_COMPENSATION, evIndex)
        b.set(CaptureRequest.CONTROL_AE_LOCK, aeLocked)

        if (Build.VERSION.SDK_INT >= 30 && zoomRange != null) {
            val zr = zoomRange!!
            b.set(CaptureRequest.CONTROL_ZOOM_RATIO, zoomRatio.coerceIn(zr.lower, zr.upper))
        } else {
            activeArray?.let { rect ->
                val z = zoomRatio.coerceAtLeast(1f)
                val cropW = (rect.width() / z).toInt()
                val cropH = (rect.height() / z).toInt()
                val dx = (rect.width() - cropW) / 2
                val dy = (rect.height() - cropH) / 2
                b.set(CaptureRequest.SCALER_CROP_REGION, Rect(dx, dy, dx + cropW, dy + cropH))
            }
        }
    }

    private fun applyControlParams() {
        val b = previewBuilder ?: return
        val s = session ?: return
        applyParamsToBuilder(b)
        try {
            s.setRepeatingRequest(b.build(), null, handler)
        } catch (_: Exception) {
        }
    }

    private fun closeInternal() {
        opened = false
        try { session?.close() } catch (_: Exception) {}
        session = null
        previewBuilder = null
        try { cameraDevice?.close() } catch (_: Exception) {}
        cameraDevice = null
        try { imageReader?.close() } catch (_: Exception) {}
        imageReader = null
        try { previewSurface?.release() } catch (_: Exception) {}
        previewSurface = null
        actualFps = 0
    }

    private fun processImage(img: Image) {
        val w = img.width
        val h = img.height
        val ySize = w * h
        val total = ySize + ySize / 2
        if (nv21Buf.size != total) nv21Buf = ByteArray(total)

        val yPlane = img.planes[0]
        val uPlane = img.planes[1]
        val vPlane = img.planes[2]

        copyY(yPlane.buffer, yPlane.rowStride, yPlane.pixelStride, w, h, nv21Buf)
        copyUVToNV21(
            uPlane.buffer, uPlane.rowStride, uPlane.pixelStride,
            vPlane.buffer, vPlane.rowStride, vPlane.pixelStride,
            w / 2, h / 2, nv21Buf, ySize,
        )

        jpegOut.reset()
        val yuv = YuvImage(nv21Buf, ImageFormat.NV21, w, h, null)
        yuv.compressToJpeg(Rect(0, 0, w, h), settings.jpegQuality.coerceIn(40, 98), jpegOut)
        val raw = jpegOut.toByteArray()

        fpsCount++
        val now = System.currentTimeMillis()
        if (now - fpsWindowStartMs >= 1000L) {
            actualFps = (fpsCount * 1000L / (now - fpsWindowStartMs).coerceAtLeast(1L)).toInt()
            fpsCount = 0
            fpsWindowStartMs = now
        }

        onFrame(raw, raw.size, w, h, effectiveRotationDegrees(), effectiveMirror())
    }

    private fun copyY(buf: java.nio.ByteBuffer, rowStride: Int, pixelStride: Int, w: Int, h: Int, dst: ByteArray) {
        buf.rewind()
        if (pixelStride == 1 && rowStride == w) {
            buf.get(dst, 0, w * h)
            return
        }
        var out = 0
        for (row in 0 until h) {
            val base = row * rowStride
            if (pixelStride == 1) {
                buf.position(base)
                buf.get(dst, out, w)
                out += w
            } else {
                for (col in 0 until w) {
                    dst[out++] = buf.get(base + col * pixelStride)
                }
            }
        }
    }

    private fun copyUVToNV21(
        uBuf: java.nio.ByteBuffer, uRow: Int, uPix: Int,
        vBuf: java.nio.ByteBuffer, vRow: Int, vPix: Int,
        cw: Int, ch: Int, dst: ByteArray, offset: Int,
    ) {
        uBuf.rewind()
        vBuf.rewind()
        var out = offset
        // Fast path: standard semi-planar NV21 where V leads interleaved VU (vPix == 2, uPix == 2, vBuf overlaps uBuf - 1).
        for (row in 0 until ch) {
            val uBase = row * uRow
            val vBase = row * vRow
            for (col in 0 until cw) {
                dst[out++] = vBuf.get(vBase + col * vPix)
                dst[out++] = uBuf.get(uBase + col * uPix)
            }
        }
    }

    private fun chooseBestSize(choices: Array<Size>, targetW: Int, targetH: Int): Size {
        val exact = choices.firstOrNull { it.width == targetW && it.height == targetH }
        if (exact != null) return exact
        return choices.minByOrNull { abs(it.width - targetW) + abs(it.height - targetH) } ?: Size(1280, 720)
    }

    private fun chooseFpsRange(ch: CameraCharacteristics, targetFps: Int): Range<Int>? {
        val ranges = ch.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES) ?: return null
        return ranges.filter { it.upper >= targetFps }.minByOrNull { abs(it.upper - targetFps) + abs(it.lower - targetFps) }
            ?: ranges.maxByOrNull { it.upper }
    }
}
