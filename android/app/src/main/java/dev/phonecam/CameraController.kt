package dev.phonecam

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.ImageFormat
import android.graphics.Matrix
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.YuvImage
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraConstrainedHighSpeedCaptureSession
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.hardware.camera2.params.MeteringRectangle
import android.hardware.camera2.params.OutputConfiguration
import android.hardware.camera2.params.SessionConfiguration
import android.media.Image
import android.media.ImageReader
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.util.Range
import android.util.Size
import android.view.Surface
import android.view.TextureView
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.math.abs
import kotlin.math.max

data class CameraInfoItem(
    val id: String,
    val openCameraId: String,
    val physicalCameraId: String?,
    val label: String,
    val shortLabel: String,
    val focalMm: Float?,
    val aperture: Float?,
    val sensorSize: Size?,
    val isFront: Boolean,
    val sensorOrientation: Int,
    val hasFlash: Boolean,
    val minZoom: Float,
    val maxZoom: Float,
    val evMin: Int,
    val evMax: Int,
    val supportsPreviewStab: Boolean,
    val supportsVideoStab: Boolean,
    val supportsOis: Boolean,
    val supportsHighSpeed60: Boolean,
    val supportsHighSpeed120: Boolean,
    val physicalIds: Set<String>,
    val resolutions: List<Size>,
)

class CameraController(
    private val ctx: Context,
    private val settings: Settings,
    private val onFrame: (data: ByteArray, length: Int, w: Int, h: Int, rotDeg: Int, mirror: Boolean, isH264: Boolean, isKeyFrame: Boolean) -> Unit,
    private val onCodecConfig: (spsPps: ByteArray) -> Unit,
    private val onStateChanged: () -> Unit,
) {
    private val mgr = ctx.getSystemService(CameraManager::class.java)
    private val thread = HandlerThread("PhoneCam-Camera2").apply { start() }
    private val handler = Handler(thread.looper)
    private val executor = Executors.newSingleThreadExecutor()
    private val callbackExecutor = Executors.newSingleThreadExecutor()

    val cameras: List<CameraInfoItem> = enumerateCameras()
    var activeInfo: CameraInfoItem = pickInitialCamera()
        private set

    private var cameraDevice: CameraDevice? = null
    private var session: CameraCaptureSession? = null
    private var previewBuilder: CaptureRequest.Builder? = null
    private var activeChars: CameraCharacteristics? = null
    private var imageReader: ImageReader? = null
    private var mediaCodec: MediaCodec? = null
    private var codecInputSurface: Surface? = null
    private var encoderThread: Thread? = null
    private val encoderRunning = AtomicBoolean(false)
    private var previewSurface: Surface? = null
    private var textureView: TextureView? = null
    private var isHighSpeedSession = false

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
    private val closeLock = java.util.concurrent.locks.ReentrantLock()
    private val closeCond = closeLock.newCondition()
    @Volatile
    private var closingDevice = false

    private var nv21Buf = ByteArray(0)
    private val jpegOut = ByteArrayOutputStream(512 * 1024)
    private var activeArray: Rect? = null
    private var zoomRange: Range<Float>? = null

    private fun buildCameraItem(
        itemId: String,
        openCameraId: String,
        physicalCameraId: String?,
        label: String,
        shortLabel: String,
        ch: CameraCharacteristics,
        fallbackFlash: Boolean = false,
    ): CameraInfoItem {
        val facing = ch.get(CameraCharacteristics.LENS_FACING) ?: CameraCharacteristics.LENS_FACING_BACK
        val isFront = facing == CameraCharacteristics.LENS_FACING_FRONT
        val orient = ch.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 90
        val flash = (ch.get(CameraCharacteristics.FLASH_INFO_AVAILABLE) == true) || fallbackFlash

        val zRange = if (Build.VERSION.SDK_INT >= 30) {
            ch.get(CameraCharacteristics.CONTROL_ZOOM_RATIO_RANGE)
        } else null
        val minZ = zRange?.lower ?: 1.0f
        val maxZ = zRange?.upper ?: (ch.get(CameraCharacteristics.SCALER_AVAILABLE_MAX_DIGITAL_ZOOM) ?: 4f)
        val evRange = ch.get(CameraCharacteristics.CONTROL_AE_COMPENSATION_RANGE)

        val stabModes = ch.get(CameraCharacteristics.CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES) ?: intArrayOf()
        val supportsPreviewStab = Build.VERSION.SDK_INT >= 33 &&
            stabModes.contains(CameraCharacteristics.CONTROL_VIDEO_STABILIZATION_MODE_PREVIEW_STABILIZATION)
        val supportsVideoStab = stabModes.contains(CameraCharacteristics.CONTROL_VIDEO_STABILIZATION_MODE_ON)
        val oisModes = ch.get(CameraCharacteristics.LENS_INFO_AVAILABLE_OPTICAL_STABILIZATION) ?: intArrayOf()
        val supportsOis = oisModes.contains(CameraCharacteristics.LENS_OPTICAL_STABILIZATION_MODE_ON)

        val map = ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
        val codecSizes = map?.getOutputSizes(MediaCodec::class.java)?.toList() ?: emptyList()
        val yuvSizes = map?.getOutputSizes(ImageFormat.YUV_420_888)?.toList() ?: emptyList()
        val common = if (codecSizes.isNotEmpty() && yuvSizes.isNotEmpty()) {
            val ySet = yuvSizes.toSet()
            codecSizes.filter { it in ySet }.ifEmpty { yuvSizes }
        } else {
            codecSizes.ifEmpty { yuvSizes }.ifEmpty { listOf(Size(1920, 1080), Size(1280, 720)) }
        }
        val hs60 = (map?.highSpeedVideoFpsRanges?.any { it.upper >= 60 } == true) ||
            (ch.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES)?.any { it.upper >= 60 } == true)
        val hs120 = map?.highSpeedVideoFpsRanges?.any { it.upper >= 120 } == true
        val focal = ch.get(CameraCharacteristics.LENS_INFO_AVAILABLE_FOCAL_LENGTHS)?.firstOrNull()
        val aperture = ch.get(CameraCharacteristics.LENS_INFO_AVAILABLE_APERTURES)?.firstOrNull()
        val activeRect = ch.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE)
        val sensorSize = activeRect?.let { Size(it.width(), it.height()) }

        return CameraInfoItem(
            id = itemId,
            openCameraId = openCameraId,
            physicalCameraId = physicalCameraId,
            label = label,
            shortLabel = shortLabel,
            focalMm = focal,
            aperture = aperture,
            sensorSize = sensorSize,
            isFront = isFront,
            sensorOrientation = orient,
            hasFlash = flash,
            minZoom = minZ.coerceAtMost(1.0f),
            maxZoom = max(1f, maxZ),
            evMin = evRange?.lower ?: 0,
            evMax = evRange?.upper ?: 0,
            supportsPreviewStab = supportsPreviewStab,
            supportsVideoStab = supportsVideoStab,
            supportsOis = supportsOis,
            supportsHighSpeed60 = hs60,
            supportsHighSpeed120 = hs120,
            physicalIds = ch.physicalCameraIds,
            resolutions = common.sortedByDescending { it.width * it.height },
        )
    }

    private fun enumerateCameras(): List<CameraInfoItem> {
        val list = mutableListOf<CameraInfoItem>()
        val usedIds = mgr.cameraIdList.toMutableSet()
        var backIdx = 0
        var frontIdx = 0
        for (id in mgr.cameraIdList) {
            val ch = mgr.getCameraCharacteristics(id)
            val facing = ch.get(CameraCharacteristics.LENS_FACING) ?: CameraCharacteristics.LENS_FACING_BACK
            val isFront = facing == CameraCharacteristics.LENS_FACING_FRONT
            val flash = ch.get(CameraCharacteristics.FLASH_INFO_AVAILABLE) == true
            val focal = ch.get(CameraCharacteristics.LENS_INFO_AVAILABLE_FOCAL_LENGTHS)?.firstOrNull()
            val suffix = focal?.let { " (${"%.1f".format(it)}mm)" } ?: ""
            val physIds = ch.physicalCameraIds

            if (isFront) {
                frontIdx++
                val label = if (frontIdx == 1) "Front$suffix" else "Front $frontIdx$suffix"
                val shortLabel = if (frontIdx == 1) "Front" else "Front $frontIdx"
                list += buildCameraItem(id, id, null, label, shortLabel, ch)
            } else {
                backIdx++
                val hasMulti = physIds.size > 1
                val base = if (backIdx == 1) "Back" else "Back $backIdx"
                val label = if (hasMulti) "$base Auto$suffix" else "$base$suffix"
                val shortLabel = if (hasMulti) "Auto" else base
                list += buildCameraItem(id, id, null, label, shortLabel, ch)

                if (hasMulti) {
                    val mainFocal = focal ?: 5.0f
                    val physEntries = physIds.mapNotNull { pid ->
                        runCatching { pid to mgr.getCameraCharacteristics(pid) }.getOrNull()
                    }.sortedBy { (_, pch) ->
                        pch.get(CameraCharacteristics.LENS_INFO_AVAILABLE_FOCAL_LENGTHS)?.firstOrNull() ?: mainFocal
                    }
                    for ((pid, pch) in physEntries) {
                        val pFocal = pch.get(CameraCharacteristics.LENS_INFO_AVAILABLE_FOCAL_LENGTHS)?.firstOrNull()
                        val pSuffix = pFocal?.let { " (${"%.1f".format(it)}mm)" } ?: ""
                        val (role, shortRole) = when {
                            pFocal != null && pFocal < mainFocal * 0.75f -> "Ultra-Wide" to "0.6x UW"
                            pFocal != null && pFocal > mainFocal * 1.4f -> "Telephoto" to "3.5x Tele"
                            else -> "Main" to "1x Main"
                        }
                        val itemId = if (usedIds.add(pid)) pid else "$id:$pid"
                        list += buildCameraItem(
                            itemId = itemId,
                            openCameraId = id,
                            physicalCameraId = pid,
                            label = "$base $role$pSuffix",
                            shortLabel = shortRole,
                            ch = pch,
                            fallbackFlash = flash,
                        )
                    }
                }
            }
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
            reconfigure()
        } else {
            start()
        }
    }

    fun detachPreview() {
        handler.post {
            if (previewSurface != null) {
                closeInternal()
                openCameraInternal()
            }
        }
    }

    fun start() {
        handler.post {
            if (opened) return@post
            openCameraInternal()
        }
    }

    fun stop() {
        handler.post { closeInternal() }
    }

    fun release() {
        handler.post {
            closeInternal()
            thread.quitSafely()
        }
        executor.shutdown()
        callbackExecutor.shutdown()
    }

    fun reconfigure() {
        handler.post {
            closeInternal()
            openCameraInternal()
            onStateChanged()
        }
    }

    fun switchCamera(targetId: String? = null) {
        handler.post {
            if (cameras.isEmpty()) return@post
            val next = if (targetId != null) {
                cameras.firstOrNull { it.id == targetId } ?: activeInfo
            } else {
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
            zoomRatio = ratio.coerceIn(activeInfo.minZoom, activeInfo.maxZoom)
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

    fun applyLiveSettings() {
        handler.post {
            applyControlParams()
            onStateChanged()
        }
    }

    fun requestSyncFrame() {
        val mc = mediaCodec ?: return
        try {
            mc.setParameters(Bundle().apply { putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0) })
        } catch (_: Exception) {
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
                if (isHighSpeedSession && s is CameraConstrainedHighSpeedCaptureSession) {
                    s.captureBurst(s.createHighSpeedRequestList(b.build()), null, handler)
                } else {
                    s.capture(b.build(), null, handler)
                }
                b.set(CaptureRequest.CONTROL_AF_TRIGGER, CaptureRequest.CONTROL_AF_TRIGGER_IDLE)
                b.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO)
                submitRepeating(b, s)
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
        val st = if (tv != null && tv.isAvailable) tv.surfaceTexture else null

        try {
            val openCh = mgr.getCameraCharacteristics(activeInfo.openCameraId)
            val ch = activeInfo.physicalCameraId?.let { mgr.getCameraCharacteristics(it) } ?: openCh
            activeChars = ch
            activeArray = ch.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE)
            if (Build.VERSION.SDK_INT >= 30) {
                zoomRange = ch.get(CameraCharacteristics.CONTROL_ZOOM_RATIO_RANGE)
            }
            val map = ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
            val useH264 = settings.codec == Settings.CODEC_H264
            val choices = (if (useH264) map?.getOutputSizes(MediaCodec::class.java) else map?.getOutputSizes(ImageFormat.YUV_420_888))
                ?: arrayOf(Size(1920, 1080), Size(1280, 720))
            activeSize = chooseBestSize(choices, settings.width, settings.height)

            if (st != null) {
                val previewChoices = map?.getOutputSizes(android.graphics.SurfaceTexture::class.java) ?: choices
                val previewSize = choosePreviewSize(previewChoices, activeSize)
                st.setDefaultBufferSize(previewSize.width, previewSize.height)
                previewSurface = Surface(st)
            } else {
                previewSurface = null
            }

            val streamTargetSurface: Surface
            if (useH264) {
                streamTargetSurface = startMediaCodec(activeSize.width, activeSize.height, settings.fps, settings.bitrateMbps)
            } else {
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
                streamTargetSurface = imageReader!!.surface
            }

            opened = true
            mgr.openCamera(activeInfo.openCameraId, callbackExecutor, object : CameraDevice.StateCallback() {
                override fun onOpened(camera: CameraDevice) {
                    cameraDevice = camera
                    createCaptureSession(camera, openCh, ch, streamTargetSurface)
                    if (tv != null && tv.isAvailable) {
                        tv.post { updatePreviewTransform(tv) }
                    }
                    onStateChanged()
                }

                override fun onDisconnected(camera: CameraDevice) {
                    camera.close()
                    cameraDevice = null
                    opened = false
                    closeLock.lock()
                    try { closingDevice = false; closeCond.signalAll() } finally { closeLock.unlock() }
                    onStateChanged()
                }

                override fun onError(camera: CameraDevice, error: Int) {
                    camera.close()
                    cameraDevice = null
                    opened = false
                    closeLock.lock()
                    try { closingDevice = false; closeCond.signalAll() } finally { closeLock.unlock() }
                    onStateChanged()
                }

                override fun onClosed(camera: CameraDevice) {
                    closeLock.lock()
                    try { closingDevice = false; closeCond.signalAll() } finally { closeLock.unlock() }
                }
            })
        } catch (_: Exception) {
            opened = false
        }
    }

    private fun startMediaCodec(w: Int, h: Int, fps: Int, bitrateMbps: Int): Surface {
        val bitrate = bitrateMbps.coerceIn(4, 80) * 1_000_000
        val fmt = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h).apply {
            setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
            setInteger(MediaFormat.KEY_BIT_RATE, bitrate)
            setInteger(MediaFormat.KEY_FRAME_RATE, fps)
            setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
            setInteger(MediaFormat.KEY_COLOR_STANDARD, MediaFormat.COLOR_STANDARD_BT709)
            setInteger(MediaFormat.KEY_PROFILE, MediaCodecInfo.CodecProfileLevel.AVCProfileHigh)
            setInteger(
                MediaFormat.KEY_LEVEL,
                if (w >= 3840 && fps >= 60) MediaCodecInfo.CodecProfileLevel.AVCLevel52
                else MediaCodecInfo.CodecProfileLevel.AVCLevel51,
            )
            if (Build.VERSION.SDK_INT >= 30) {
                setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
            }
        }
        val mc = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
        try {
            mc.configure(fmt, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        } catch (_: Exception) {
            // Fallback without explicit profile/level if sensor size exceeds level limits.
            val fallback = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h).apply {
                setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
                setInteger(MediaFormat.KEY_BIT_RATE, bitrate)
                setInteger(MediaFormat.KEY_FRAME_RATE, fps)
                setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
            }
            mc.configure(fallback, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        }
        val surf = mc.createInputSurface()
        mc.start()
        mediaCodec = mc
        codecInputSurface = surf
        encoderRunning.set(true)

        encoderThread = Thread({
            val info = MediaCodec.BufferInfo()
            while (encoderRunning.get()) {
                val idx = try {
                    mc.dequeueOutputBuffer(info, 25_000L)
                } catch (_: Exception) {
                    break
                }
                if (idx >= 0) {
                    try {
                        val buf = mc.getOutputBuffer(idx)
                        if (buf != null && info.size > 0) {
                            buf.position(info.offset)
                            buf.limit(info.offset + info.size)
                            val bytes = ByteArray(info.size)
                            buf.get(bytes)
                            val isConfig = (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0
                            val isKey = (info.flags and MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0
                            if (isConfig) {
                                onCodecConfig(bytes)
                            } else {
                                tickFps()
                                onFrame(
                                    bytes, bytes.size,
                                    activeSize.width, activeSize.height,
                                    effectiveRotationDegrees(), effectiveMirror(),
                                    true, isKey,
                                )
                            }
                        }
                    } finally {
                        try { mc.releaseOutputBuffer(idx, false) } catch (_: Exception) {}
                    }
                }
            }
        }, "PhoneCam-H264").apply { start() }

        return surf
    }

    private fun createCaptureSession(
        camera: CameraDevice,
        openCh: CameraCharacteristics,
        ch: CameraCharacteristics,
        streamSurface: Surface,
    ) {
        val ps = previewSurface
        try {
            val map = ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
            val hsRanges = if (ps != null && settings.fps >= 60 && settings.codec == Settings.CODEC_H264 && map != null) {
                runCatching { map.getHighSpeedVideoFpsRangesFor(activeSize) }.getOrNull()
                    ?.filter { it.upper >= settings.fps }
            } else null

            val useHighSpeed = !hsRanges.isNullOrEmpty()
            isHighSpeedSession = useHighSpeed

            val builder = camera.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply {
                if (ps != null) addTarget(ps)
                addTarget(streamSurface)
                if (useHighSpeed) {
                    val r = hsRanges.minByOrNull { abs(it.upper - settings.fps) + abs(it.lower - settings.fps) }!!
                    set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, r)
                } else {
                    chooseFpsRange(ch, settings.fps, settings.lockConstantFps)?.let {
                        set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, it)
                    }
                }
            }
            previewBuilder = builder
            applyParamsToBuilder(builder, ch)

            val outputs = mutableListOf<OutputConfiguration>()
            val useCases = if (Build.VERSION.SDK_INT >= 33) {
                openCh.get(CameraCharacteristics.SCALER_AVAILABLE_STREAM_USE_CASES) ?: longArrayOf()
            } else longArrayOf()
            val pinPhysicalId = activeInfo.physicalCameraId
            if (ps != null) {
                val previewOut = OutputConfiguration(ps)
                if (pinPhysicalId != null) previewOut.setPhysicalCameraId(pinPhysicalId)
                if (Build.VERSION.SDK_INT >= 33 &&
                    useCases.contains(CameraCharacteristics.SCALER_AVAILABLE_STREAM_USE_CASES_PREVIEW.toLong())
                ) {
                    previewOut.streamUseCase = CameraCharacteristics.SCALER_AVAILABLE_STREAM_USE_CASES_PREVIEW.toLong()
                }
                outputs += previewOut
            }
            val streamOut = OutputConfiguration(streamSurface)
            if (pinPhysicalId != null) streamOut.setPhysicalCameraId(pinPhysicalId)
            if (Build.VERSION.SDK_INT >= 33 &&
                useCases.contains(CameraCharacteristics.SCALER_AVAILABLE_STREAM_USE_CASES_VIDEO_RECORD.toLong())
            ) {
                streamOut.streamUseCase = CameraCharacteristics.SCALER_AVAILABLE_STREAM_USE_CASES_VIDEO_RECORD.toLong()
            }
            outputs += streamOut
            val sessionType = if (useHighSpeed) {
                SessionConfiguration.SESSION_HIGH_SPEED
            } else {
                SessionConfiguration.SESSION_REGULAR
            }
            val cfg = SessionConfiguration(
                sessionType,
                outputs,
                executor,
                object : CameraCaptureSession.StateCallback() {
                    override fun onConfigured(s: CameraCaptureSession) {
                        session = s
                        submitRepeating(builder, s)
                    }

                    override fun onConfigureFailed(s: CameraCaptureSession) {
                        if (useHighSpeed || pinPhysicalId != null) {
                            isHighSpeedSession = false
                            createRegularFallback(camera, ch, ps, streamSurface, pinPhysicalId)
                        }
                    }
                },
            )
            camera.createCaptureSession(cfg)
        } catch (_: Exception) {
        }
    }

    private fun createRegularFallback(
        camera: CameraDevice,
        ch: CameraCharacteristics,
        ps: Surface?,
        streamSurface: Surface,
        pinPhysicalId: String? = activeInfo.physicalCameraId,
    ) {
        try {
            val builder = camera.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply {
                if (ps != null) addTarget(ps)
                addTarget(streamSurface)
                chooseFpsRange(ch, settings.fps, settings.lockConstantFps)?.let {
                    set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, it)
                }
            }
            previewBuilder = builder
            applyParamsToBuilder(builder, ch)
            val outs = buildList {
                if (ps != null) {
                    add(OutputConfiguration(ps).apply { if (pinPhysicalId != null) setPhysicalCameraId(pinPhysicalId) })
                }
                add(OutputConfiguration(streamSurface).apply { if (pinPhysicalId != null) setPhysicalCameraId(pinPhysicalId) })
            }
            val cfg = SessionConfiguration(
                SessionConfiguration.SESSION_REGULAR,
                outs,
                executor,
                object : CameraCaptureSession.StateCallback() {
                    override fun onConfigured(s: CameraCaptureSession) {
                        session = s
                        submitRepeating(builder, s)
                    }

                    override fun onConfigureFailed(s: CameraCaptureSession) {}
                },
            )
            camera.createCaptureSession(cfg)
        } catch (_: Exception) {
        }
    }

    private fun submitRepeating(builder: CaptureRequest.Builder, s: CameraCaptureSession) {
        try {
            if (isHighSpeedSession && s is CameraConstrainedHighSpeedCaptureSession) {
                s.setRepeatingBurst(s.createHighSpeedRequestList(builder.build()), null, handler)
            } else {
                s.setRepeatingRequest(builder.build(), null, handler)
            }
        } catch (_: Exception) {
        }
    }

    private fun applyParamsToBuilder(b: CaptureRequest.Builder, ch: CameraCharacteristics? = activeChars) {
        b.set(CaptureRequest.CONTROL_MODE, CaptureRequest.CONTROL_MODE_AUTO)
        b.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO)
        b.set(CaptureRequest.CONTROL_AE_ANTIBANDING_MODE, CaptureRequest.CONTROL_AE_ANTIBANDING_MODE_AUTO)
        b.set(CaptureRequest.CONTROL_AWB_MODE, settings.awbMode)

        // Match Nothing stock camera: face-priority metering & simple face detection.
        val scenes = ch?.get(CameraCharacteristics.CONTROL_AVAILABLE_SCENE_MODES) ?: intArrayOf()
        if (scenes.contains(CaptureRequest.CONTROL_SCENE_MODE_FACE_PRIORITY)) {
            b.set(CaptureRequest.CONTROL_SCENE_MODE, CaptureRequest.CONTROL_SCENE_MODE_FACE_PRIORITY)
        }
        val faces = ch?.get(CameraCharacteristics.STATISTICS_INFO_AVAILABLE_FACE_DETECT_MODES) ?: intArrayOf()
        if (faces.contains(CaptureRequest.STATISTICS_FACE_DETECT_MODE_SIMPLE)) {
            b.set(CaptureRequest.STATISTICS_FACE_DETECT_MODE, CaptureRequest.STATISTICS_FACE_DETECT_MODE_SIMPLE)
        }

        // Optical + Preview/Video stabilization (Nothing stock uses PREVIEW_STABILIZATION).
        if (settings.stabilization) {
            if (activeInfo.supportsPreviewStab && Build.VERSION.SDK_INT >= 33) {
                b.set(
                    CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE,
                    CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE_PREVIEW_STABILIZATION,
                )
            } else if (activeInfo.supportsVideoStab) {
                b.set(
                    CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE,
                    CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE_ON,
                )
            }
            if (activeInfo.supportsOis) {
                b.set(CaptureRequest.LENS_OPTICAL_STABILIZATION_MODE, CaptureRequest.LENS_OPTICAL_STABILIZATION_MODE_ON)
            }
        } else {
            b.set(CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE, CaptureRequest.CONTROL_VIDEO_STABILIZATION_MODE_OFF)
            if (activeInfo.supportsOis) {
                b.set(CaptureRequest.LENS_OPTICAL_STABILIZATION_MODE, CaptureRequest.LENS_OPTICAL_STABILIZATION_MODE_OFF)
            }
        }

        // Match Nothing stock camera: use FAST ISP modes so 4K/60fps never stalls on still-capture QnnDsp pipelines.
        setIfSupported(b, ch?.get(CameraCharacteristics.EDGE_AVAILABLE_EDGE_MODES), CaptureRequest.EDGE_MODE, CaptureRequest.EDGE_MODE_FAST)
        setIfSupported(b, ch?.get(CameraCharacteristics.NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES), CaptureRequest.NOISE_REDUCTION_MODE, CaptureRequest.NOISE_REDUCTION_MODE_FAST)
        setIfSupported(b, ch?.get(CameraCharacteristics.COLOR_CORRECTION_AVAILABLE_ABERRATION_MODES), CaptureRequest.COLOR_CORRECTION_ABERRATION_MODE, CaptureRequest.COLOR_CORRECTION_ABERRATION_MODE_FAST)
        setIfSupported(b, ch?.get(CameraCharacteristics.HOT_PIXEL_AVAILABLE_HOT_PIXEL_MODES), CaptureRequest.HOT_PIXEL_MODE, CaptureRequest.HOT_PIXEL_MODE_FAST)
        setIfSupported(b, ch?.get(CameraCharacteristics.SHADING_AVAILABLE_MODES), CaptureRequest.SHADING_MODE, CaptureRequest.SHADING_MODE_FAST)
        setIfSupported(b, ch?.get(CameraCharacteristics.TONEMAP_AVAILABLE_TONE_MAP_MODES), CaptureRequest.TONEMAP_MODE, CaptureRequest.TONEMAP_MODE_FAST)
        b.set(CaptureRequest.COLOR_CORRECTION_MODE, CaptureRequest.COLOR_CORRECTION_MODE_FAST)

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

    private fun setIfSupported(
        b: CaptureRequest.Builder,
        supported: IntArray?,
        key: CaptureRequest.Key<Int>,
        preferred: Int,
    ) {
        if (supported != null && supported.contains(preferred)) {
            b.set(key, preferred)
        }
    }

    private fun applyControlParams() {
        val b = previewBuilder ?: return
        val s = session ?: return
        applyParamsToBuilder(b)
        submitRepeating(b, s)
    }

    private fun closeInternal() {
        opened = false
        isHighSpeedSession = false
        encoderRunning.set(false)
        try { session?.close() } catch (_: Exception) {}
        session = null
        previewBuilder = null
        val dev = cameraDevice
        cameraDevice = null
        if (dev != null) {
            closeLock.lock()
            try { closingDevice = true } finally { closeLock.unlock() }
            try { dev.close() } catch (_: Exception) {
                closeLock.lock()
                try { closingDevice = false; closeCond.signalAll() } finally { closeLock.unlock() }
            }
            closeLock.lock()
            try {
                val deadline = System.nanoTime() + 600_000_000L
                while (closingDevice) {
                    val rem = deadline - System.nanoTime()
                    if (rem <= 0L) break
                    try { closeCond.awaitNanos(rem) } catch (_: InterruptedException) { break }
                }
                closingDevice = false
            } finally {
                closeLock.unlock()
            }
        }
        try { mediaCodec?.stop() } catch (_: Exception) {}
        try { mediaCodec?.release() } catch (_: Exception) {}
        mediaCodec = null
        try { encoderThread?.join(500) } catch (_: Exception) {}
        encoderThread = null
        try { codecInputSurface?.release() } catch (_: Exception) {}
        codecInputSurface = null
        try { imageReader?.close() } catch (_: Exception) {}
        imageReader = null
        try { previewSurface?.release() } catch (_: Exception) {}
        previewSurface = null
        actualFps = 0
    }

    private fun tickFps() {
        fpsCount++
        val now = System.currentTimeMillis()
        if (now - fpsWindowStartMs >= 1000L) {
            actualFps = (fpsCount * 1000L / (now - fpsWindowStartMs).coerceAtLeast(1L)).toInt()
            fpsCount = 0
            fpsWindowStartMs = now
        }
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

        tickFps()
        onFrame(raw, raw.size, w, h, effectiveRotationDegrees(), effectiveMirror(), false, true)
    }

    private fun copyY(buf: ByteBuffer, rowStride: Int, pixelStride: Int, w: Int, h: Int, dst: ByteArray) {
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
        uBuf: ByteBuffer, uRow: Int, uPix: Int,
        vBuf: ByteBuffer, vRow: Int, vPix: Int,
        cw: Int, ch: Int, dst: ByteArray, offset: Int,
    ) {
        uBuf.rewind()
        vBuf.rewind()
        var out = offset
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
        return choices.minByOrNull { abs(it.width - targetW) + abs(it.height - targetH) } ?: Size(1920, 1080)
    }

    private fun choosePreviewSize(choices: Array<Size>, target: Size): Size {
        val targetRatio = target.width.toFloat() / target.height.toFloat()
        val capped = choices.filter { it.width <= 1920 && it.height <= 1080 }
        val pool = if (capped.isNotEmpty()) capped else choices.toList()
        return pool.filter { abs(it.width.toFloat() / it.height.toFloat() - targetRatio) < 0.03f }
            .maxByOrNull { it.width * it.height }
            ?: pool.minByOrNull { abs(it.width - 1280) + abs(it.height - 720) }
            ?: target
    }

    private fun chooseFpsRange(ch: CameraCharacteristics, targetFps: Int, lockConstant: Boolean): Range<Int>? {
        val effTarget = if (targetFps > 60 && !activeInfo.supportsHighSpeed120) 60 else targetFps
        val ranges = ch.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES) ?: return null
        val matching = ranges.filter { it.upper >= effTarget }
        if (matching.isEmpty() && effTarget >= 60) {
            return if (lockConstant) Range(effTarget, effTarget) else Range(30, effTarget)
        }
        val pool = if (matching.isNotEmpty()) matching else ranges.toList()
        return if (lockConstant) {
            pool.minByOrNull { abs(it.upper - effTarget) + abs(it.lower - effTarget) }
        } else {
            // Prefer Nothing stock-like variable lower bound (e.g. [15, 30]) for cleaner low-light exposure.
            pool.filter { it.upper == effTarget && it.lower < it.upper }.minByOrNull { it.lower }
                ?: pool.minByOrNull { abs(it.upper - effTarget) }
        }
    }
}
