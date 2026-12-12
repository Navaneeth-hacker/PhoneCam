package dev.phonecam

import org.json.JSONArray
import org.json.JSONObject
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.IOException
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.net.URLDecoder
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.ArrayDeque
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock

class FramePacket(
    val data: ByteArray,
    val length: Int,
    val width: Int,
    val height: Int,
    val rotDeg: Int,
    val mirror: Boolean,
    val isH264: Boolean,
    val isKeyFrame: Boolean,
    val isConfig: Boolean = false,
)

class StreamServer(
    private val settings: Settings,
    private val getCamera: () -> CameraController?,
    private val onClientCountChanged: (Int) -> Unit,
    private val onRemoteUiRefresh: () -> Unit,
) {
    private val running = AtomicBoolean(false)
    private var serverSocket: ServerSocket? = null
    private var acceptThread: Thread? = null
    private val clients = CopyOnWriteArrayList<ClientSession>()
    @Volatile
    private var cachedSpsPps: ByteArray? = null

    val clientCount: Int get() = clients.size

    fun start(port: Int = settings.port) {
        if (running.getAndSet(true)) return
        acceptThread = Thread({
            try {
                val ss = ServerSocket().apply {
                    reuseAddress = true
                    bind(InetSocketAddress(port))
                }
                serverSocket = ss
                while (running.get()) {
                    val sock = try {
                        ss.accept()
                    } catch (_: IOException) {
                        break
                    }
                    sock.tcpNoDelay = true
                    sock.soTimeout = 15_000
                    Thread({ handleSocket(sock) }, "PhoneCam-Client").start()
                }
            } catch (_: Exception) {
            } finally {
                running.set(false)
            }
        }, "PhoneCam-Accept").apply { start() }
    }

    fun stop() {
        running.set(false)
        try { serverSocket?.close() } catch (_: Exception) {}
        serverSocket = null
        for (c in clients) c.close()
        clients.clear()
        cachedSpsPps = null
        onClientCountChanged(0)
    }

    fun restart(newPort: Int) {
        stop()
        start(newPort)
    }

    fun onCodecConfig(spsPps: ByteArray) {
        val copy = spsPps.copyOf()
        cachedSpsPps = copy
        val cam = getCamera() ?: return
        val pkt = FramePacket(
            data = copy,
            length = copy.size,
            width = cam.activeSize.width,
            height = cam.activeSize.height,
            rotDeg = cam.effectiveRotationDegrees(),
            mirror = cam.effectiveMirror(),
            isH264 = true,
            isKeyFrame = true,
            isConfig = true,
        )
        for (c in clients) {
            if (c.binary) c.offer(pkt)
        }
    }

    fun pushFrame(
        data: ByteArray,
        length: Int,
        w: Int,
        h: Int,
        rotDeg: Int,
        mirror: Boolean,
        isH264: Boolean,
        isKeyFrame: Boolean,
    ) {
        if (clients.isEmpty()) return
        val copy = data.copyOf(length)
        val pkt = FramePacket(copy, length, w, h, rotDeg, mirror, isH264, isKeyFrame)
        for (c in clients) c.offer(pkt)
    }

    private fun handleSocket(sock: Socket) {
        try {
            val ins = BufferedInputStream(sock.getInputStream())
            val reqLine = readLine(ins) ?: run {
                sock.close()
                return
            }
            while (true) {
                val line = readLine(ins) ?: break
                if (line.isEmpty()) break
            }

            val parts = reqLine.split(' ')
            val target = if (parts.size >= 2) parts[1] else "/"
            val qIdx = target.indexOf('?')
            val path = if (qIdx >= 0) target.substring(0, qIdx) else target
            val query = if (qIdx >= 0) target.substring(qIdx + 1) else ""

            when (path) {
                "/stream" -> streamClient(sock, binary = true)
                "/video", "/mjpeg" -> streamClient(sock, binary = false)
                "/status.json" -> {
                    sendJson(sock, buildStatusJson())
                    sock.close()
                }
                "/cmd" -> {
                    applyCommand(parseQuery(query))
                    sendJson(sock, buildStatusJson())
                    sock.close()
                }
                "/" -> {
                    sendHtml(sock, WEB_UI_HTML)
                    sock.close()
                }
                else -> {
                    sendNotFound(sock)
                    sock.close()
                }
            }
        } catch (_: Exception) {
            try { sock.close() } catch (_: Exception) {}
        }
    }

    private fun streamClient(sock: Socket, binary: Boolean) {
        sock.soTimeout = 0
        val out = BufferedOutputStream(sock.getOutputStream(), 256 * 1024)
        if (binary) {
            out.write(
                (
                    "HTTP/1.1 200 OK\r\n" +
                        "Content-Type: application/octet-stream\r\n" +
                        "Cache-Control: no-cache\r\n" +
                        "Connection: close\r\n\r\n"
                    ).toByteArray(Charsets.US_ASCII)
            )
        } else {
            out.write(
                (
                    "HTTP/1.1 200 OK\r\n" +
                        "Content-Type: multipart/x-mixed-replace; boundary=phonecamframe\r\n" +
                        "Cache-Control: no-cache, no-store, must-revalidate\r\n" +
                        "Connection: close\r\n\r\n"
                    ).toByteArray(Charsets.US_ASCII)
            )
        }
        out.flush()

        val cam = getCamera()
        val isH264 = settings.codec == Settings.CODEC_H264
        val session = ClientSession(sock, out, binary, expectH264Start = (binary && isH264))
        if (binary && isH264 && cam != null) {
            cachedSpsPps?.let { cfg ->
                session.offer(
                    FramePacket(
                        data = cfg,
                        length = cfg.size,
                        width = cam.activeSize.width,
                        height = cam.activeSize.height,
                        rotDeg = cam.effectiveRotationDegrees(),
                        mirror = cam.effectiveMirror(),
                        isH264 = true,
                        isKeyFrame = true,
                        isConfig = true,
                    )
                )
            }
            cam.requestSyncFrame()
        }

        clients += session
        onClientCountChanged(clients.size)
        try {
            session.loop()
        } finally {
            clients -= session
            session.close()
            onClientCountChanged(clients.size)
        }
    }

    private fun buildStatusJson(): String {
        val cam = getCamera()
        val obj = JSONObject()
        if (cam != null) {
            obj.put("cameraId", cam.activeInfo.id)
                .put("cameraLabel", cam.activeInfo.label)
                .put("isFront", cam.activeInfo.isFront)
                .put("hasFlash", cam.activeInfo.hasFlash)
                .put("torch", cam.torchOn)
                .put("zoom", cam.zoomRatio.toDouble())
                .put("minZoom", cam.activeInfo.minZoom.toDouble())
                .put("maxZoom", cam.activeInfo.maxZoom.toDouble())
                .put("ev", cam.evIndex)
                .put("evMin", cam.activeInfo.evMin)
                .put("evMax", cam.activeInfo.evMax)
                .put("aeLock", cam.aeLocked)
                .put("width", cam.activeSize.width)
                .put("height", cam.activeSize.height)
                .put("fps", settings.fps)
                .put("actualFps", cam.actualFps)
                .put("codec", settings.codec)
                .put("bitrateMbps", settings.bitrateMbps)
                .put("stabilization", settings.stabilization)
                .put("awbMode", settings.awbMode)
                .put("rotDeg", cam.effectiveRotationDegrees())
                .put("mirror", cam.effectiveMirror())
                .put("quality", settings.jpegQuality)
                .put("orientationMode", settings.orientationMode)
                .put("clients", clients.size)
            val arr = JSONArray()
            for (c in cam.cameras) {
                arr.put(
                    JSONObject()
                        .put("id", c.id)
                        .put("label", c.label)
                        .put("shortLabel", c.shortLabel)
                        .put("front", c.isFront)
                        .put("focalMm", c.focalMm?.toDouble())
                        .put("aperture", c.aperture?.toDouble())
                        .put("hs120", c.supportsHighSpeed120),
                )
            }
            obj.put("cameras", arr)
        } else {
            obj.put("error", "camera unavailable")
        }
        return obj.toString()
    }

    private fun applyCommand(params: Map<String, String>) {
        val cam = getCamera() ?: return
        var needReconfig = false
        params["camera"]?.let { v ->
            if (v == "next") cam.switchCamera(null) else cam.switchCamera(v)
        }
        params["torch"]?.let { v ->
            when (v) {
                "toggle" -> cam.setTorch(!cam.torchOn)
                "on", "1", "true" -> cam.setTorch(true)
                "off", "0", "false" -> cam.setTorch(false)
            }
        }
        params["zoom"]?.toFloatOrNull()?.let { cam.setZoom(it) }
        params["ev"]?.toIntOrNull()?.let { cam.setExposure(it) }
        params["aeLock"]?.let { v ->
            when (v) {
                "toggle" -> cam.setAeLock(!cam.aeLocked)
                "1", "true" -> cam.setAeLock(true)
                "0", "false" -> cam.setAeLock(false)
            }
        }
        params["stabilization"]?.let { v ->
            settings.stabilization = (v == "1" || v == "true" || (v == "toggle" && !settings.stabilization))
            settings.save()
            cam.applyLiveSettings()
        }
        params["awb"]?.toIntOrNull()?.let { m ->
            settings.awbMode = m
            settings.save()
            cam.applyLiveSettings()
        }
        params["mirror"]?.let { v ->
            settings.mirror = when (v) {
                "toggle" -> !settings.mirror
                "1", "true" -> true
                else -> false
            }
            settings.save()
        }
        params["quality"]?.toIntOrNull()?.let { q ->
            settings.jpegQuality = q.coerceIn(40, 98)
            settings.save()
        }
        params["bitrate"]?.toIntOrNull()?.let { mb ->
            settings.bitrateMbps = mb.coerceIn(4, 80)
            settings.save()
            needReconfig = true
        }
        params["codec"]?.let { c ->
            if (c == Settings.CODEC_H264 || c == Settings.CODEC_MJPEG) {
                if (settings.codec != c) {
                    settings.codec = c
                    settings.save()
                    cachedSpsPps = null
                    needReconfig = true
                }
            }
        }
        params["orientation"]?.toIntOrNull()?.let { m ->
            settings.orientationMode = m.coerceIn(0, 2)
            settings.save()
        }
        params["res"]?.let { r ->
            val sp = r.lowercase().split('x')
            if (sp.size == 2) {
                val w = sp[0].toIntOrNull()
                val h = sp[1].toIntOrNull()
                val fps = params["fps"]?.toIntOrNull() ?: settings.fps
                if (w != null && h != null) {
                    cam.setResolution(w, h, fps)
                    needReconfig = false
                }
            }
        } ?: params["fps"]?.toIntOrNull()?.let { fps ->
            cam.setResolution(settings.width, settings.height, fps)
            needReconfig = false
        }
        if (needReconfig) cam.reconfigure()
        if (params["sync"] == "1" || params["sync"] == "true") {
            cam.requestSyncFrame()
        }
        params["focus"]?.let { f ->
            val sp = f.split(',')
            if (sp.size == 2) {
                val nx = sp[0].toFloatOrNull()
                val ny = sp[1].toFloatOrNull()
                if (nx != null && ny != null) cam.focusAt(nx, ny)
            }
        }
        onRemoteUiRefresh()
    }

    private fun parseQuery(query: String): Map<String, String> {
        if (query.isEmpty()) return emptyMap()
        val map = LinkedHashMap<String, String>()
        for (pair in query.split('&')) {
            val eq = pair.indexOf('=')
            if (eq > 0) {
                val k = URLDecoder.decode(pair.substring(0, eq), "UTF-8")
                val v = URLDecoder.decode(pair.substring(eq + 1), "UTF-8")
                map[k] = v
            }
        }
        return map
    }

    private fun readLine(ins: BufferedInputStream): String? {
        val sb = StringBuilder()
        while (true) {
            val b = ins.read()
            if (b == -1) return if (sb.isEmpty()) null else sb.toString()
            if (b == '\n'.code) break
            if (b != '\r'.code) sb.append(b.toChar())
        }
        return sb.toString()
    }

    private fun sendJson(sock: Socket, json: String) {
        val bytes = json.toByteArray(Charsets.UTF_8)
        val hdr = (
            "HTTP/1.1 200 OK\r\n" +
                "Content-Type: application/json\r\n" +
                "Content-Length: ${bytes.size}\r\n" +
                "Cache-Control: no-cache\r\n" +
                "Connection: close\r\n\r\n"
            ).toByteArray(Charsets.US_ASCII)
        sock.getOutputStream().apply {
            write(hdr)
            write(bytes)
            flush()
        }
    }

    private fun sendHtml(sock: Socket, html: String) {
        val bytes = html.toByteArray(Charsets.UTF_8)
        val hdr = (
            "HTTP/1.1 200 OK\r\n" +
                "Content-Type: text/html; charset=utf-8\r\n" +
                "Content-Length: ${bytes.size}\r\n" +
                "Cache-Control: no-cache\r\n" +
                "Connection: close\r\n\r\n"
            ).toByteArray(Charsets.US_ASCII)
        sock.getOutputStream().apply {
            write(hdr)
            write(bytes)
            flush()
        }
    }

    private fun sendNotFound(sock: Socket) {
        sock.getOutputStream().apply {
            write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".toByteArray(Charsets.US_ASCII))
            flush()
        }
    }

    private class ClientSession(
        private val sock: Socket,
        private val out: BufferedOutputStream,
        val binary: Boolean,
        expectH264Start: Boolean,
    ) {
        private val lock = ReentrantLock()
        private val cond = lock.newCondition()
        private val queue = ArrayDeque<FramePacket>(64)
        private var waitingForKeyframe = expectH264Start
        @Volatile
        private var closed = false
        private val headerBuf = ByteBuffer.allocate(16).order(ByteOrder.BIG_ENDIAN)

        fun offer(pkt: FramePacket) {
            if (pkt.isH264 && !binary) return
            lock.withLock {
                if (closed) return
                if (!pkt.isH264) {
                    // MJPEG: keep only the latest frame for minimal latency.
                    queue.clear()
                    queue.addLast(pkt)
                    cond.signal()
                    return
                }
                if (waitingForKeyframe && !pkt.isConfig && !pkt.isKeyFrame) {
                    return
                }
                if (pkt.isKeyFrame && !pkt.isConfig) {
                    waitingForKeyframe = false
                }
                if (queue.size >= 60) {
                    // Slow client fallback: drop queued frames until next keyframe.
                    queue.clear()
                    if (!pkt.isConfig && !pkt.isKeyFrame) {
                        waitingForKeyframe = true
                        return
                    }
                }
                queue.addLast(pkt)
                cond.signal()
            }
        }

        fun loop() {
            while (!closed) {
                val pkt: FramePacket = lock.withLock {
                    while (!closed && queue.isEmpty()) {
                        cond.await()
                    }
                    if (closed) null else queue.pollFirst()
                } ?: continue

                try {
                    if (binary) {
                        var flags = if (pkt.mirror) 1 else 0
                        if (pkt.isH264) flags = flags or 2
                        headerBuf.clear()
                        headerBuf.put('P'.code.toByte())
                        headerBuf.put('C'.code.toByte())
                        headerBuf.put('A'.code.toByte())
                        headerBuf.put('M'.code.toByte())
                        headerBuf.putInt(pkt.length)
                        headerBuf.putShort(pkt.width.toShort())
                        headerBuf.putShort(pkt.height.toShort())
                        headerBuf.putShort(pkt.rotDeg.toShort())
                        headerBuf.put(flags.toByte())
                        headerBuf.put(0.toByte())
                        out.write(headerBuf.array())
                        out.write(pkt.data, 0, pkt.length)
                        out.flush()
                    } else {
                        val partHdr = (
                            "--phonecamframe\r\n" +
                                "Content-Type: image/jpeg\r\n" +
                                "Content-Length: ${pkt.length}\r\n\r\n"
                            ).toByteArray(Charsets.US_ASCII)
                        out.write(partHdr)
                        out.write(pkt.data, 0, pkt.length)
                        out.write("\r\n".toByteArray(Charsets.US_ASCII))
                        out.flush()
                    }
                } catch (_: IOException) {
                    break
                }
            }
        }

        fun close() {
            lock.withLock {
                closed = true
                queue.clear()
                cond.signalAll()
            }
            try { sock.close() } catch (_: Exception) {}
        }
    }

    private companion object {
        const val WEB_UI_HTML = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8" />
<meta name="viewport" content="width=device-width,initial-scale=1" />
<title>PhoneCam Control</title>
<style>
  body { margin:0; font-family:system-ui,sans-serif; background:#0b1120; color:#e2e8f0; display:flex; flex-direction:column; align-items:center; padding:16px; }
  h1 { margin:0 0 8px; font-size:20px; color:#34d399; }
  #meta { font-size:13px; color:#94a3b8; margin-bottom:12px; }
  img { max-width:min(96vw,960px); max-height:68vh; border-radius:10px; border:1px solid #1e293b; background:#000; }
  .bar { display:flex; flex-wrap:wrap; gap:8px; margin-top:14px; justify-content:center; }
  button, select { background:#1e293b; color:#f8fafc; border:1px solid #334155; border-radius:8px; padding:8px 14px; font-size:14px; cursor:pointer; }
  button:hover { background:#334155; }
  label { display:flex; align-items:center; gap:6px; font-size:13px; background:#1e293b; padding:6px 12px; border-radius:8px; border:1px solid #334155; }
</style>
</head>
<body>
  <h1>PhoneCam Live Feed</h1>
  <div id="meta">Connecting...</div>
  <img id="feed" src="/video" alt="Switch to MJPEG for browser live preview (H.264 streams directly to phonecam receiver)" />
  <div class="bar">
    <select id="cam" onchange="cmd('camera='+this.value)"></select>
    <button onclick="cmd('camera=next')">Next Sensor</button>
    <button onclick="cmd('torch=toggle')">Torch</button>
    <button onclick="cmd('stabilization=toggle')">OIS/EIS</button>
    <button onclick="cmd('mirror=toggle')">Mirror</button>
    <button onclick="cmd('codec=mjpeg');location.reload()">MJPEG Preview</button>
    <button onclick="cmd('codec=h264')">H.264 Max Quality</button>
    <select id="res" onchange="cmd('res='+this.value)">
      <option value="1280x720">1280x720 (HD)</option>
      <option value="1920x1080" selected>1920x1080 (FHD)</option>
      <option value="3840x2160">3840x2160 (4K UHD)</option>
      <option value="4096x3072">4096x3072 (Full 4:3)</option>
    </select>
    <select id="fps" onchange="cmd('fps='+this.value)">
      <option value="24">24 fps</option>
      <option value="30" selected>30 fps</option>
      <option value="60">60 fps</option>
      <option value="120">120 fps</option>
    </select>
    <label>Zoom <input id="zoom" type="range" min="0.6" max="10" step="0.1" value="1" oninput="cmd('zoom='+this.value)" /></label>
  </div>
<script>
async function cmd(q) {
  const r = await fetch('/cmd?' + q);
  update(await r.json());
}
async function poll() {
  try {
    const r = await fetch('/status.json');
    update(await r.json());
  } catch (e) {}
}
function update(s) {
  if (!s || s.error) return;
  document.getElementById('meta').textContent =
    s.cameraLabel + ' · ' + s.width + 'x' + s.height + ' @ ' + s.actualFps + 'fps (' + s.codec.toUpperCase() + ') · zoom ' + Number(s.zoom).toFixed(1) + 'x · clients ' + s.clients;
  const z = document.getElementById('zoom');
  z.min = s.minZoom || 0.6;
  z.max = s.maxZoom || 10;
  z.value = s.zoom || 1;
  const camSel = document.getElementById('cam');
  if (Array.isArray(s.cameras)) {
    const key = s.cameras.map(c => c.id + ':' + c.label).join('|');
    if (camSel.dataset.key !== key) {
      camSel.dataset.key = key;
      camSel.innerHTML = '';
      for (const c of s.cameras) {
        const opt = document.createElement('option');
        opt.value = c.id;
        opt.textContent = c.label;
        camSel.appendChild(opt);
      }
    }
    camSel.value = s.cameraId;
  }
  const fpsSel = document.getElementById('fps');
  if (fpsSel && s.fps) fpsSel.value = String(s.fps);
  const resSel = document.getElementById('res');
  if (resSel && s.width && s.height) resSel.value = s.width + 'x' + s.height;
}
setInterval(poll, 1500);
poll();
</script>
</body>
</html>"""
    }
}
