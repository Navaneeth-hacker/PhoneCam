package dev.phonecam

import android.Manifest
import android.annotation.SuppressLint
import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.SurfaceTexture
import android.graphics.drawable.GradientDrawable
import android.hardware.camera2.CaptureRequest
import android.hardware.display.DisplayManager
import android.net.ConnectivityManager
import android.net.LinkProperties
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.text.InputType
import android.util.Size
import android.view.Display
import android.view.GestureDetector
import android.view.Gravity
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.TextureView
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.TextView
import java.net.Inet4Address
import java.net.NetworkInterface
import kotlin.math.abs

class MainActivity : Activity() {
    private lateinit var settings: Settings
    private lateinit var server: StreamServer
    private var camera: CameraController? = null

    private lateinit var root: FrameLayout
    private lateinit var preview: TextureView
    private lateinit var focusOverlay: FocusReticleView
    private lateinit var topCard: LinearLayout
    private lateinit var statusDot: View
    private lateinit var statusTitle: TextView
    private lateinit var statusAddr: TextView
    private lateinit var lensBar: LinearLayout
    private lateinit var sensorBar: LinearLayout
    private lateinit var bottomBar: LinearLayout
    private lateinit var flipBtn: TextView
    private lateinit var torchBtn: TextView
    private lateinit var resBtn: TextView
    private lateinit var evBtn: TextView
    private lateinit var orientBtn: TextView
    private lateinit var dimOverlay: FrameLayout
    private lateinit var permBox: LinearLayout

    private val uiHandler = Handler(Looper.getMainLooper())
    private var dimmed = false
    private var lastLensKey = ""
    private var lastSensorKey = ""

    private val displayListener = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(id: Int) {}
        override fun onDisplayRemoved(id: Int) {}
        override fun onDisplayChanged(id: Int) = syncDisplayRotation()
    }

    private val statusTicker = object : Runnable {
        override fun run() {
            refreshUi()
            uiHandler.postDelayed(this, 1000L)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        settings = Settings(this)
        server = StreamServer(
            settings = settings,
            getCamera = { camera },
            onClientCountChanged = { uiHandler.post { refreshUi() } },
            onRemoteUiRefresh = { uiHandler.post { refreshUi() } },
        )

        buildUi()
        setContentView(root)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        if (Build.VERSION.SDK_INT >= 28) {
            window.attributes = window.attributes.apply {
                layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
            }
        }

        ensurePermissionsAndStart()
    }

    override fun onResume() {
        super.onResume()
        hideSystemBars()
        getSystemService(DisplayManager::class.java).registerDisplayListener(displayListener, null)
        syncDisplayRotation()
        if (hasCameraPerm()) {
            camera?.start()
        }
        uiHandler.post(statusTicker)
    }

    override fun onPause() {
        uiHandler.removeCallbacks(statusTicker)
        getSystemService(DisplayManager::class.java).unregisterDisplayListener(displayListener)
        super.onPause()
    }

    override fun onDestroy() {
        camera?.release()
        server.stop()
        stopService(Intent(this, StreamService::class.java))
        super.onDestroy()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) hideSystemBars()
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_PERM && hasCameraPerm()) {
            permBox.visibility = View.GONE
            initCameraAndServer()
        }
    }

    private fun hasCameraPerm(): Boolean =
        checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED

    private fun ensurePermissionsAndStart() {
        val missing = mutableListOf<String>()
        if (!hasCameraPerm()) missing += Manifest.permission.CAMERA
        if (Build.VERSION.SDK_INT >= 33 &&
            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        ) {
            missing += Manifest.permission.POST_NOTIFICATIONS
        }
        if (missing.isEmpty()) {
            permBox.visibility = View.GONE
            initCameraAndServer()
        } else {
            permBox.visibility = if (hasCameraPerm()) View.GONE else View.VISIBLE
            requestPermissions(missing.toTypedArray(), REQ_PERM)
        }
    }

    private fun initCameraAndServer() {
        if (camera == null) {
            camera = CameraController(
                ctx = this,
                settings = settings,
                onFrame = { data, len, w, h, rot, mir, isH264, isKey ->
                    server.pushFrame(data, len, w, h, rot, mir, isH264, isKey)
                },
                onCodecConfig = { spsPps -> server.onCodecConfig(spsPps) },
                onStateChanged = { uiHandler.post { refreshUi() } },
            )
            syncDisplayRotation()
            camera?.attachPreview(preview)
        }
        server.start(settings.port)
        startForegroundService(
            Intent(this, StreamService::class.java)
                .putExtra(StreamService.EXTRA_TEXT, "Listening on ${localIp() ?: "USB"}:${settings.port}")
        )
        refreshUi()
    }

    private fun syncDisplayRotation() {
        val rot = currentDisplay().rotation
        camera?.let {
            it.displayRotation = rot
            preview.post { it.updatePreviewTransform(preview) }
        }
    }

    private fun currentDisplay(): Display =
        if (Build.VERSION.SDK_INT >= 30) display!! else @Suppress("DEPRECATION") windowManager.defaultDisplay

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    @SuppressLint("ClickableViewAccessibility")
    private fun buildUi() {
        root = FrameLayout(this).apply { setBackgroundColor(Color.BLACK) }

        preview = TextureView(this).apply {
            surfaceTextureListener = object : TextureView.SurfaceTextureListener {
                override fun onSurfaceTextureAvailable(st: SurfaceTexture, w: Int, h: Int) {
                    camera?.let {
                        it.attachPreview(this@apply)
                        it.updatePreviewTransform(this@apply)
                    }
                }

                override fun onSurfaceTextureSizeChanged(st: SurfaceTexture, w: Int, h: Int) {
                    camera?.updatePreviewTransform(this@apply)
                }

                override fun onSurfaceTextureDestroyed(st: SurfaceTexture): Boolean {
                    camera?.detachPreview()
                    return true
                }

                override fun onSurfaceTextureUpdated(st: SurfaceTexture) {}
            }
        }
        root.addView(preview, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))

        focusOverlay = FocusReticleView(this)
        root.addView(focusOverlay, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))

        val scaleDetector = ScaleGestureDetector(this, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
            override fun onScale(detector: ScaleGestureDetector): Boolean {
                val c = camera ?: return false
                c.setZoom(c.zoomRatio * detector.scaleFactor)
                return true
            }
        })
        val gestureDetector = GestureDetector(this, object : GestureDetector.SimpleOnGestureListener() {
            override fun onSingleTapConfirmed(e: MotionEvent): Boolean {
                val c = camera ?: return false
                if (preview.width > 0 && preview.height > 0) {
                    c.focusAt(e.x / preview.width, e.y / preview.height)
                    focusOverlay.showAt(e.x, e.y)
                }
                return true
            }
        })
        preview.setOnTouchListener { _, e ->
            scaleDetector.onTouchEvent(e)
            gestureDetector.onTouchEvent(e)
            true
        }

        // Top status bar
        val topWrap = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(12), dp(10), dp(12), dp(6))
        }
        topCard = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            background = pillBg(0xB80F172A.toInt(), 14)
            setPadding(dp(12), dp(8), dp(12), dp(8))
            setOnClickListener { showCameraPicker() }
        }
        statusDot = View(this).apply {
            background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(0xFFF59E0B.toInt())
            }
        }
        topCard.addView(statusDot, LinearLayout.LayoutParams(dp(10), dp(10)).apply { rightMargin = dp(10) })

        val statusTextCol = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        statusTitle = TextView(this).apply {
            setTextColor(Color.WHITE)
            textSize = 12.5f
            typeface = android.graphics.Typeface.DEFAULT_BOLD
            text = "PhoneCam Ready"
        }
        statusAddr = TextView(this).apply {
            setTextColor(0xFF94A3B8.toInt())
            textSize = 11f
            typeface = android.graphics.Typeface.MONOSPACE
            text = "Wi-Fi: --  ·  USB: :47470"
        }
        statusTextCol.addView(statusTitle)
        statusTextCol.addView(statusAddr)
        topCard.addView(statusTextCol)

        val dimBtn = actionIcon("☾", "Dim") { setDimmed(true) }
        topWrap.addView(topCard, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f).apply { rightMargin = dp(8) })
        topWrap.addView(dimBtn)
        root.addView(topWrap, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP))

        if (Build.VERSION.SDK_INT >= 28) {
            topWrap.setOnApplyWindowInsetsListener { v, insets ->
                val cutout = insets.displayCutout
                val topPad = maxOf(dp(12), cutout?.safeInsetTop ?: 0)
                val leftPad = maxOf(dp(12), cutout?.safeInsetLeft ?: 0)
                val rightPad = maxOf(dp(12), cutout?.safeInsetRight ?: 0)
                v.setPadding(leftPad, topPad, rightPad, dp(6))
                insets
            }
        }

        // Bottom column: 1-tap physical sensor switcher + zoom pills + control dock
        val bottomCol = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
        }

        sensorBar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            background = pillBg(0xB00F172A.toInt(), 20)
            setPadding(dp(6), dp(4), dp(6), dp(4))
        }
        bottomCol.addView(
            sensorBar,
            LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = dp(6)
            },
        )

        lensBar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            background = pillBg(0xB00F172A.toInt(), 20)
            setPadding(dp(6), dp(4), dp(6), dp(4))
        }
        bottomCol.addView(
            lensBar,
            LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = dp(8)
            },
        )

        bottomBar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            background = pillBg(0xC80F172A.toInt(), 18)
            setPadding(dp(8), dp(8), dp(8), dp(8))
        }
        flipBtn = dockBtn("⇄", "Flip") { camera?.switchCamera() }.also {
            it.setOnLongClickListener { showCameraPicker(); true }
        }
        torchBtn = dockBtn("⚡", "Torch") {
            val c = camera ?: return@dockBtn
            c.setTorch(!c.torchOn)
        }
        resBtn = dockBtn("4K", "1080p") { showVideoDialog() }
        evBtn = dockBtn("☀", "EV 0") { showExposureDialog() }
        orientBtn = dockBtn("↻", "Auto") { showOrientationDialog() }
        val cfgBtn = dockBtn("⚙", "Setup") { showSettingsDialog() }

        for (b in listOf(flipBtn, torchBtn, resBtn, evBtn, orientBtn, cfgBtn)) {
            bottomBar.addView(b, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        }
        bottomCol.addView(bottomBar, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))

        root.addView(
            bottomCol,
            FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM).apply {
                setMargins(dp(12), dp(8), dp(12), dp(14))
            },
        )

        // Power-save dim overlay
        dimOverlay = FrameLayout(this).apply {
            setBackgroundColor(Color.BLACK)
            visibility = View.GONE
            addView(TextView(this@MainActivity).apply {
                text = "PhoneCam streaming in power-save mode\nTap anywhere to wake screen"
                setTextColor(0x55FFFFFF)
                gravity = Gravity.CENTER
                textSize = 13f
            }, FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.CENTER))
            setOnClickListener { setDimmed(false) }
        }
        root.addView(dimOverlay, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))

        // Camera permission prompt
        permBox = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            setBackgroundColor(0xEE0B1120.toInt())
            visibility = View.GONE
            addView(TextView(this@MainActivity).apply {
                text = "PhoneCam needs Camera access to stream video to your PC."
                setTextColor(Color.WHITE)
                textSize = 15f
                gravity = Gravity.CENTER
                setPadding(dp(24), 0, dp(24), dp(16))
            })
            addView(Button(this@MainActivity).apply {
                text = "Grant Camera Permission"
                setOnClickListener { ensurePermissionsAndStart() }
            })
        }
        root.addView(permBox, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))
    }

    private fun actionIcon(icon: String, sub: String, onClick: () -> Unit): TextView = TextView(this).apply {
        text = "$icon\n$sub"
        setTextColor(Color.WHITE)
        textSize = 11f
        gravity = Gravity.CENTER
        background = pillBg(0xB80F172A.toInt(), 14)
        setPadding(dp(12), dp(6), dp(12), dp(6))
        setOnClickListener { onClick() }
    }

    private fun dockBtn(icon: String, sub: String, onClick: () -> Unit): TextView = TextView(this).apply {
        text = "$icon\n$sub"
        setTextColor(Color.WHITE)
        textSize = 11.5f
        gravity = Gravity.CENTER
        setPadding(dp(4), dp(6), dp(4), dp(6))
        setOnClickListener { onClick() }
    }

    private fun pillBg(color: Int, radiusDp: Int) = GradientDrawable().apply {
        setColor(color)
        cornerRadius = dp(radiusDp).toFloat()
        setStroke(dp(1), 0x33FFFFFF)
    }

    private fun setDimmed(on: Boolean) {
        dimmed = on
        dimOverlay.visibility = if (on) View.VISIBLE else View.GONE
        window.attributes = window.attributes.apply {
            screenBrightness = if (on) 0.01f else WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE
        }
    }

    private fun refreshSensorBar(cam: CameraController) {
        if (cam.cameras.size <= 2) {
            sensorBar.visibility = View.GONE
            return
        }
        sensorBar.visibility = View.VISIBLE
        val key = "${cam.activeInfo.id}:${cam.cameras.joinToString(",") { it.id }}"
        if (key == lastSensorKey) return
        lastSensorKey = key

        sensorBar.removeAllViews()
        for (c in cam.cameras) {
            val selected = (c.id == cam.activeInfo.id)
            val tv = TextView(this).apply {
                text = c.shortLabel
                textSize = 11f
                typeface = android.graphics.Typeface.DEFAULT_BOLD
                setTextColor(if (selected) 0xFF0B1120.toInt() else 0xFFCBD5E1.toInt())
                background = GradientDrawable().apply {
                    cornerRadius = dp(12).toFloat()
                    setColor(if (selected) 0xFF34D399.toInt() else Color.TRANSPARENT)
                }
                setPadding(dp(9), dp(4), dp(9), dp(4))
                setOnClickListener { cam.switchCamera(c.id) }
            }
            sensorBar.addView(tv)
        }
    }

    private fun refreshLensBar(cam: CameraController) {
        val stops = buildList {
            if (cam.activeInfo.minZoom <= 0.65f) {
                add(0.6f)
                add(1.0f)
                if (cam.activeInfo.maxZoom >= 2.0f) add(2.0f)
                if (cam.activeInfo.maxZoom >= 3.5f) add(3.5f)
                if (cam.activeInfo.maxZoom >= 5.0f) add(5.0f)
                if (cam.activeInfo.maxZoom >= 10.0f) add(10.0f)
            } else {
                add(1.0f)
                if (cam.activeInfo.maxZoom >= 2.0f) add(2.0f)
                if (cam.activeInfo.maxZoom >= 4.0f) add(4.0f)
                if (cam.activeInfo.maxZoom >= 8.0f) add(8.0f)
            }
        }
        val key = "${cam.activeInfo.id}:${stops.joinToString(",")}:${"%.1f".format(cam.zoomRatio)}"
        if (key == lastLensKey) return
        lastLensKey = key

        val activeStop = stops.minByOrNull { abs(it - cam.zoomRatio) } ?: 1.0f
        lensBar.removeAllViews()
        for (z in stops) {
            val selected = abs(z - activeStop) < 0.2f && abs(z - cam.zoomRatio) < 0.35f
            val label = if (z % 1.0f != 0f) "${"%.1f".format(z)}x" else "${z.toInt()}x"
            val tv = TextView(this).apply {
                text = if (selected) "${"%.1f".format(cam.zoomRatio).removeSuffix(".0")}x" else label
                textSize = 12f
                typeface = android.graphics.Typeface.DEFAULT_BOLD
                setTextColor(if (selected) 0xFF0B1120.toInt() else Color.WHITE)
                background = GradientDrawable().apply {
                    cornerRadius = dp(14).toFloat()
                    setColor(if (selected) 0xFF34D399.toInt() else Color.TRANSPARENT)
                }
                setPadding(dp(11), dp(5), dp(11), dp(5))
                setOnClickListener { cam.setZoom(z) }
            }
            lensBar.addView(tv)
        }
    }

    private fun refreshUi() {
        val cam = camera
        val nClients = server.clientCount
        val ip = localIp()
        val dotColor = if (nClients > 0) 0xFF10B981.toInt() else 0xFFF59E0B.toInt()
        (statusDot.background as? GradientDrawable)?.setColor(dotColor)

        if (cam != null) {
            refreshSensorBar(cam)
            refreshLensBar(cam)
            val stateLabel = if (nClients > 0) "Streaming ($nClients)" else "Ready"
            val stabTag = if (settings.stabilization && (cam.activeInfo.supportsPreviewStab || cam.activeInfo.supportsOis)) " · STAB" else ""
            val codecTag = if (settings.codec == Settings.CODEC_H264) "H.264 ${settings.bitrateMbps}M" else "MJPEG ${settings.jpegQuality}%"
            statusTitle.text = "$stateLabel · ${cam.activeInfo.label} · ${cam.activeSize.width}×${cam.activeSize.height} @ ${cam.actualFps}fps · $codecTag$stabTag"
            flipBtn.text = "⇄\n${cam.activeInfo.shortLabel}"
            torchBtn.text = if (cam.torchOn) "⚡\nOn" else "⚡\nOff"
            torchBtn.alpha = if (cam.activeInfo.hasFlash) 1f else 0.38f
            resBtn.text = "${if (settings.codec == Settings.CODEC_H264) "H264" else "JPG"}\n${cam.activeSize.height}p"
            evBtn.text = "☀\nEV ${cam.evIndex}"
            orientBtn.text = when (settings.orientationMode) {
                Settings.ORIENT_LANDSCAPE -> "↻\nLand"
                Settings.ORIENT_PORTRAIT -> "↻\nPort"
                else -> "↻\nAuto"
            }
        }
        statusAddr.text = "Wi-Fi ${ip ?: "none"}:${settings.port}  ·  USB :${settings.port}"
    }

    private fun showCameraPicker() {
        val cam = camera ?: return
        val items = cam.cameras.map { c ->
            val ap = c.aperture?.let { "f/${"%.1f".format(it)}" } ?: ""
            val res = c.sensorSize?.let { "${it.width}×${it.height}" } ?: ""
            val meta = listOf(ap, res).filter { it.isNotEmpty() }.joinToString(" · ")
            if (meta.isNotEmpty()) "${c.label} ($meta)" else c.label
        }.toTypedArray()
        val cur = cam.cameras.indexOfFirst { it.id == cam.activeInfo.id }.coerceAtLeast(0)
        AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Select Camera Sensor")
            .setSingleChoiceItems(items, cur) { d, which ->
                cam.switchCamera(cam.cameras[which].id)
                d.dismiss()
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun showVideoDialog() {
        val cam = camera ?: return
        val avail = cam.activeInfo.resolutions
        val candidates = listOf(
            Triple("4096 × 3072 (Full Sensor 4:3)", 4096, 3072),
            Triple("3840 × 2160 (4K UHD)", 3840, 2160),
            Triple("3280 × 2464 (Full Front 4:3)", 3280, 2464),
            Triple("2560 × 1920 (QHD 4:3)", 2560, 1920),
            Triple("1920 × 1080 (Full HD)", 1920, 1080),
            Triple("1280 × 720 (HD)", 1280, 720),
            Triple("640 × 480 (VGA)", 640, 480),
        ).filter { (_, w, h) -> avail.any { it.width == w && it.height == h } }
            .ifEmpty { listOf(Triple("1920 × 1080", 1920, 1080), Triple("1280 × 720", 1280, 720)) }

        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(12), dp(20), dp(8))
        }

        box.addView(TextView(this).apply { text = "Resolution (Stock Sensor Modes)"; setTextColor(0xFF94A3B8.toInt()) })
        var selW = settings.width
        var selH = settings.height
        val resGroup = RadioGroup(this).apply {
            candidates.forEach { (label, w, h) ->
                addView(RadioButton(this@MainActivity).apply {
                    text = label
                    isChecked = (w == selW && h == selH)
                    setOnClickListener { selW = w; selH = h }
                })
            }
        }
        box.addView(resGroup)

        box.addView(TextView(this).apply { text = "Codec"; setTextColor(0xFF94A3B8.toInt()); setPadding(0, dp(10), 0, 0) })
        var selCodec = settings.codec
        val codecGroup = RadioGroup(this).apply {
            listOf(
                Settings.CODEC_H264 to "H.264 Hardware (Max Quality / 4K / Low Bandwidth)",
                Settings.CODEC_MJPEG to "MJPEG (Direct Browser Preview)",
            ).forEach { (c, label) ->
                addView(RadioButton(this@MainActivity).apply {
                    text = label
                    isChecked = (c == selCodec)
                    setOnClickListener { selCodec = c }
                })
            }
        }
        box.addView(codecGroup)

        var bitrate = settings.bitrateMbps
        val brLabel = TextView(this).apply { text = "H.264 Bitrate: $bitrate Mbps"; setPadding(0, dp(10), 0, 0) }
        val brSeek = SeekBar(this).apply {
            max = 76 // 4..80 Mbps
            progress = (bitrate - 4).coerceIn(0, 76)
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(s: SeekBar?, p: Int, fromUser: Boolean) {
                    bitrate = 4 + p
                    brLabel.text = "H.264 Bitrate: $bitrate Mbps"
                }
                override fun onStartTrackingTouch(s: SeekBar?) {}
                override fun onStopTrackingTouch(s: SeekBar?) {}
            })
        }
        box.addView(brLabel)
        box.addView(brSeek)

        box.addView(TextView(this).apply { text = "Target FPS"; setTextColor(0xFF94A3B8.toInt()); setPadding(0, dp(10), 0, 0) })
        var selFps = settings.fps
        val fpsOpts = buildList {
            add(24)
            add(30)
            add(60)
            if (cam.activeInfo.supportsHighSpeed120) add(120)
        }
        val fpsGroup = RadioGroup(this).apply {
            fpsOpts.forEach { f ->
                addView(RadioButton(this@MainActivity).apply {
                    text = if (f == 120) "$f fps (High-Speed 1080p/720p)" else "$f fps"
                    isChecked = (f == selFps)
                    setOnClickListener { selFps = f }
                })
            }
        }
        box.addView(fpsGroup)

        var stab = settings.stabilization
        box.addView(CheckBox(this).apply {
            text = "OIS + Morpho EIS Stabilization (uncheck for lowest latency)"
            isChecked = stab
            setOnCheckedChangeListener { _, v -> stab = v }
        })

        var lockFps = settings.lockConstantFps
        box.addView(CheckBox(this).apply {
            text = "Lock constant FPS (uncheck for brighter low-light exposure)"
            isChecked = lockFps
            setOnCheckedChangeListener { _, v -> lockFps = v }
        })

        var q = settings.jpegQuality
        val qLabel = TextView(this).apply { text = "MJPEG Quality: $q%"; setPadding(0, dp(10), 0, 0) }
        val qSeek = SeekBar(this).apply {
            max = 58
            progress = (q - 40).coerceIn(0, 58)
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(s: SeekBar?, p: Int, fromUser: Boolean) {
                    q = 40 + p
                    qLabel.text = "MJPEG Quality: $q%"
                }
                override fun onStartTrackingTouch(s: SeekBar?) {}
                override fun onStopTrackingTouch(s: SeekBar?) {}
            })
        }
        box.addView(qLabel)
        box.addView(qSeek)

        AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Video Format & Quality")
            .setView(ScrollView(this).apply { addView(box) })
            .setPositiveButton("Apply") { _, _ ->
                settings.codec = selCodec
                settings.bitrateMbps = bitrate
                settings.jpegQuality = q
                settings.stabilization = stab
                settings.lockConstantFps = lockFps
                settings.save()
                cam.setResolution(selW, selH, selFps)
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun showExposureDialog() {
        val cam = camera ?: return
        val min = cam.activeInfo.evMin
        val max = cam.activeInfo.evMax
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(12), dp(20), dp(8))
        }
        var ev = cam.evIndex
        val evLabel = TextView(this).apply { text = "Exposure Compensation: $ev" }
        val evSeek = SeekBar(this).apply {
            this.max = (max - min).coerceAtLeast(1)
            progress = (ev - min).coerceIn(0, this.max)
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(s: SeekBar?, p: Int, fromUser: Boolean) {
                    ev = min + p
                    evLabel.text = "Exposure Compensation: $ev"
                    cam.setExposure(ev)
                }
                override fun onStartTrackingTouch(s: SeekBar?) {}
                override fun onStopTrackingTouch(s: SeekBar?) {}
            })
        }
        val aeLock = CheckBox(this).apply {
            text = "Lock Auto-Exposure (AE Lock)"
            isChecked = cam.aeLocked
            setOnCheckedChangeListener { _, checked -> cam.setAeLock(checked) }
        }
        box.addView(evLabel)
        box.addView(evSeek)
        box.addView(aeLock)

        box.addView(TextView(this).apply { text = "White Balance"; setTextColor(0xFF94A3B8.toInt()); setPadding(0, dp(10), 0, 0) })
        val wbOpts = listOf(
            CaptureRequest.CONTROL_AWB_MODE_AUTO to "Auto (Stock)",
            CaptureRequest.CONTROL_AWB_MODE_DAYLIGHT to "Daylight",
            CaptureRequest.CONTROL_AWB_MODE_CLOUDY_DAYLIGHT to "Cloudy",
            CaptureRequest.CONTROL_AWB_MODE_INCANDESCENT to "Tungsten / Warm Indoor",
            CaptureRequest.CONTROL_AWB_MODE_FLUORESCENT to "Fluorescent",
        )
        val wbGroup = RadioGroup(this).apply {
            wbOpts.forEach { (mode, label) ->
                addView(RadioButton(this@MainActivity).apply {
                    text = label
                    isChecked = (mode == settings.awbMode)
                    setOnClickListener {
                        settings.awbMode = mode
                        settings.save()
                        cam.applyLiveSettings()
                    }
                })
            }
        }
        box.addView(wbGroup)

        AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Exposure & White Balance")
            .setView(ScrollView(this).apply { addView(box) })
            .setPositiveButton("Done", null)
            .setNeutralButton("Reset") { _, _ ->
                settings.awbMode = CaptureRequest.CONTROL_AWB_MODE_AUTO
                settings.save()
                cam.setAeLock(false)
                cam.setExposure(0)
                cam.applyLiveSettings()
            }
            .show()
    }

    private fun showOrientationDialog() {
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(12), dp(20), dp(8))
        }
        var mode = settings.orientationMode
        val rg = RadioGroup(this).apply {
            listOf("Auto (follow phone rotation)", "Lock Landscape", "Lock Portrait").forEachIndexed { idx, label ->
                addView(RadioButton(this@MainActivity).apply {
                    text = label
                    isChecked = (idx == mode)
                    setOnClickListener { mode = idx }
                })
            }
        }
        var mir = settings.mirror
        val mirCb = CheckBox(this).apply {
            text = "Mirror image horizontally"
            isChecked = mir
            setOnCheckedChangeListener { _, checked -> mir = checked }
        }
        box.addView(rg)
        box.addView(mirCb)

        AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Orientation & Mirror")
            .setView(box)
            .setPositiveButton("Apply") { _, _ ->
                settings.orientationMode = mode
                settings.mirror = mir
                settings.save()
                camera?.let { preview.post { it.updatePreviewTransform(preview) } }
                refreshUi()
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun showSettingsDialog() {
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(12), dp(20), dp(8))
        }
        box.addView(TextView(this).apply { text = "Server Port (USB & Wi-Fi)"; setTextColor(0xFF94A3B8.toInt()) })
        val portEdit = EditText(this).apply {
            inputType = InputType.TYPE_CLASS_NUMBER
            setText(settings.port.toString())
            setSingleLine()
        }
        box.addView(portEdit)

        var autoMir = settings.autoMirrorFront
        box.addView(CheckBox(this).apply {
            text = "Auto-mirror Front camera"
            isChecked = autoMir
            setOnCheckedChangeListener { _, v -> autoMir = v }
        })

        AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("PhoneCam Settings")
            .setView(box)
            .setPositiveButton("Save") { _, _ ->
                val newPort = portEdit.text.toString().toIntOrNull()?.coerceIn(1024, 65535) ?: settings.port
                val portChanged = newPort != settings.port
                settings.port = newPort
                settings.autoMirrorFront = autoMir
                settings.save()
                if (portChanged) server.restart(newPort)
                refreshUi()
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun localIp(): String? {
        try {
            val cm = getSystemService(ConnectivityManager::class.java)
            val lp: LinkProperties? = cm?.getLinkProperties(cm.activeNetwork)
            val fromCm = lp?.linkAddresses?.map { it.address }
                ?.firstOrNull { it is Inet4Address && !it.isLoopbackAddress }?.hostAddress
            if (!fromCm.isNullOrEmpty()) return fromCm
        } catch (_: Exception) {}
        return try {
            NetworkInterface.getNetworkInterfaces().toList()
                .flatMap { it.inetAddresses.toList() }
                .firstOrNull { it is Inet4Address && !it.isLoopbackAddress && it.isSiteLocalAddress }
                ?.hostAddress
        } catch (_: Exception) {
            null
        }
    }

    private fun hideSystemBars() {
        if (Build.VERSION.SDK_INT >= 30) {
            window.insetsController?.apply {
                hide(WindowInsets.Type.systemBars())
                systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            }
        } else {
            @Suppress("DEPRECATION")
            window.decorView.systemUiVisibility = (
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    or View.SYSTEM_UI_FLAG_FULLSCREEN
                    or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    or View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                    or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                )
        }
    }

    private class FocusReticleView(ctx: android.content.Context) : View(ctx) {
        private var fx = -1f
        private var fy = -1f
        private val dp = resources.displayMetrics.density
        private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 2f * dp
            color = 0xFF34D399.toInt()
        }
        private val hideRun = Runnable { fx = -1f; invalidate() }

        fun showAt(x: Float, y: Float) {
            fx = x; fy = y
            removeCallbacks(hideRun)
            postDelayed(hideRun, 900L)
            invalidate()
        }

        override fun onDraw(canvas: Canvas) {
            if (fx >= 0f && fy >= 0f) {
                canvas.drawCircle(fx, fy, 28f * dp, paint)
            }
        }
    }

    private companion object {
        const val REQ_PERM = 100
    }
}
