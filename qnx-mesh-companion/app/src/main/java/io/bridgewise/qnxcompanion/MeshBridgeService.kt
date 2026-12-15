package io.bridgewise.qnxcompanion

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Intent
import android.os.Build
import android.os.IBinder
import android.util.Log
import androidx.core.app.NotificationCompat
import io.bridgewise.mesh.BridgewiseMesh
import io.bridgewise.mesh.MeshConfig
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import java.net.InetAddress

/**
 * Foreground service that bridges UDP frames from qnx-mesh-bridge into the Bridgewise Mesh.
 *
 * Lifecycle:
 *   1. MainActivity calls startService() when user taps "Start Bridge"
 *   2. Service initializes the BridgewiseMesh SDK with the test app key
 *   3. UdpFrameListener binds to port 9876 and waits for datagrams
 *   4. Each received frame is injected via BridgewiseMesh.sendFrame()
 *   5. When the mesh returns a reply, it's sent back to the QNX bridge via UDP
 *   6. stopService() tears down the listener and SDK
 *
 * The service runs as a foreground service so Android doesn't kill it when the
 * app is backgrounded during the hackathon demo (hospital Wi-Fi off scenario).
 */
class MeshBridgeService : Service() {

    companion object {
        private const val TAG = "MeshBridgeService"
        private const val CHANNEL_ID = "qnx_mesh_bridge_channel"
        private const val NOTIFICATION_ID = 1001

        const val ACTION_START = "io.bridgewise.qnxcompanion.START_BRIDGE"
        const val ACTION_STOP = "io.bridgewise.qnxcompanion.STOP_BRIDGE"

        // Callback interface for the activity to observe state changes
        var onStatusChanged: ((status: String) -> Unit)? = null
        var onFrameCountUpdated: ((received: Int, sent: Int) -> Unit)? = null

        /**
         * Latest counters, published by the service.
         *
         * The activity polls these rather than relying only on the push
         * callback: when the phone screen sleeps the activity is paused and
         * drops its callbacks, so a pushed-only counter freezes on screen
         * while frames keep arriving.
         */
        @Volatile
        var framesReceived: Int = 0
        @Volatile
        var repliesSent: Int = 0

        /**
         * Mesh relay statistics from the SDK.
         *
         * On a phone acting as a relay (not the receiver) the frame counters
         * stay at zero — it forwards other phones' frames instead of
         * receiving them over UDP. These numbers are what proves the BLE hop
         * happened: [relayedFrames] counts frames forwarded over BLE and
         * [meshPeers] the number of linked phones.
         */
        @Volatile
        var relayedFrames: Int = 0
        @Volatile
        var meshPeers: Int = 0
        @Volatile
        var uploadedFrames: Int = 0
    }

    private val serviceScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private lateinit var udpListener: UdpFrameListener

    @Volatile
    var isRunning = false
        private set

    override fun onCreate() {
        super.onCreate()
        createNotificationChannel()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_START -> startBridge()
            ACTION_STOP -> stopBridge()
        }
        return START_STICKY
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onDestroy() {
        stopBridge()
        serviceScope.cancel()
        super.onDestroy()
    }

    // -------------------------------------------------------------------------
    // Bridge lifecycle
    // -------------------------------------------------------------------------

    private fun startBridge() {
        if (isRunning) return

        // Move to foreground immediately so Android keeps us alive
        val notification = buildNotification("QNX Mesh Bridge: Starting...")
        startForeground(NOTIFICATION_ID, notification)

        serviceScope.launch {
            try {
                // Initialize the Bridgewise Mesh SDK.
                // Uses the test app key from BuildConfig; in production this comes
                // from the organisation portal at mesh.lorapay.io/portal.
                initMeshSdk()

                // Set up the UDP listener.
                // When a frame arrives from qnx-mesh-bridge, inject it into the mesh.
                udpListener = UdpFrameListener(port = BuildConfig.UDP_LISTEN_PORT) { frameBytes, senderAddr, senderPort ->
                    handleIncomingFrame(frameBytes, senderAddr, senderPort)
                }
                udpListener.start()

                isRunning = true
                updateNotification("QNX Mesh Bridge: Listening on UDP ${BuildConfig.UDP_LISTEN_PORT}")
                reportStatus("Listening for frames on UDP port ${BuildConfig.UDP_LISTEN_PORT}")

                // Periodically update the activity with counters
                launchCounterReporter()

            } catch (e: Exception) {
                Log.e(TAG, "Failed to start bridge", e)
                reportStatus("Error: ${e.message}")
                stopBridge()
            }
        }
    }

    private fun stopBridge() {
        if (!isRunning && !::udpListener.isInitialized) {
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf()
            return
        }

        isRunning = false
        if (::udpListener.isInitialized) {
            udpListener.stop()
        }

        // Tear down mesh SDK relay (stops BLE scanning/advertising + cloud uploads)
        try {
            BridgewiseMesh.stop()
            Log.i(TAG, "Mesh bridge stopped")
        } catch (e: Exception) {
            Log.w(TAG, "Error stopping mesh SDK", e)
        }

        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf()
        reportStatus("Stopped")
    }

    // -------------------------------------------------------------------------
    // Mesh SDK integration
    // -------------------------------------------------------------------------

    /**
     * Initialize the BridgewiseMesh SDK.
     *
     * SDK API (BridgewiseMesh.kt:109):
     *   BridgewiseMesh.init(context, MeshConfig(appKey, baseUrl))
     *   BridgewiseMesh.start()   // enables BLE relay + cloud upload
     *
     * The app key is public (shipped in the APK by design). We guard the log
     * behind BuildConfig.DEBUG so production builds never emit it to logcat.
     */
    private fun initMeshSdk() {
        try {
            Log.i(TAG, "Initializing BridgewiseMesh SDK...")
            if (BuildConfig.DEBUG) {
                Log.d(TAG, "  Base URL: ${BuildConfig.MESH_BASE_URL}")
            }

            val config = MeshConfig(
                appKey = BuildConfig.MESH_APP_KEY,
                baseUrl = BuildConfig.MESH_BASE_URL,
                // Pin the Cloud's key when the demo runs against a local
                // Cloud: the built-in key belongs to the production Cloud.
                cloudPublicKey = BuildConfig.MESH_CLOUD_PUBLIC_KEY.takeIf { it.isNotBlank() },
                logging = BuildConfig.DEBUG
            )
            BridgewiseMesh.init(this@MeshBridgeService, config)
            BridgewiseMesh.start()

            reportStatus("Mesh SDK initialized")
        } catch (e: Exception) {
            Log.e(TAG, "SDK init failed", e)
            throw e
        }
    }

    /**
     * Handle a frame received from qnx-mesh-bridge over UDP.
     *
     * The frame is a complete Bridgewise Mesh v2 routed frame:
     *   header(56) + dest_id(8) + envelope(variable) + signature(64)
     *
     * We inject it into the mesh using BridgewiseMesh.sendFrame(), which:
     *   1. Broadcasts it over BLE to nearby relay phones
     *   2. If this phone has internet, also uploads it to the Cloud
     *   3. Waits for a reply (sealed back to our node's reply key)
     *   4. Returns the reply bytes
     *
     * The reply is then sent back to the QNX bridge via UDP.
     */
    private suspend fun handleIncomingFrame(
        frameBytes: ByteArray,
        senderAddress: InetAddress,
        senderPort: Int
    ) {
        Log.d(TAG, "Injecting ${frameBytes.size}-byte frame into mesh from ${senderAddress.hostAddress}")
        reportStatus("Received frame (${frameBytes.size} bytes), injecting into mesh...")

        try {
            // SDK API (BridgewiseMesh.kt:239-250): callback-based, not suspend.
            // sendFrame returns a Cancellable; the reply arrives via FrameCallback.onReply.
            BridgewiseMesh.sendFrame(
                frame = frameBytes,
                expectSignedBy = emptyList(), // accept any trusted signer
                timeoutMs = 90_000,
                resendEveryMs = 15_000,
                onBroadcast = { peers ->
                    reportStatus("Relayed to $peers nearby phones")
                },
                callback = BridgewiseMesh.FrameCallback { replyBytes ->
                    // FrameCallback is not a suspend context; launch a coroutine
                    // so we can call the suspend sendReply function.
                    serviceScope.launch {
                        if (replyBytes != null) {
                            udpListener.sendReply(replyBytes, senderAddress, senderPort)
                            reportStatus("Reply forwarded to QNX bridge (${replyBytes.size} bytes)")
                        } else {
                            reportStatus("No reply received (timeout)")
                        }
                    }
                }
            )
            Log.i(TAG, "Frame submitted to mesh (${frameBytes.size} bytes)")
            reportStatus("Frame in mesh, waiting for relay...")

        } catch (e: Exception) {
            Log.e(TAG, "Failed to send frame through mesh", e)
            reportStatus("Mesh error: ${e.message}")
        }
    }

    // -------------------------------------------------------------------------
    // UI helpers
    // -------------------------------------------------------------------------

    private fun launchCounterReporter() {
        serviceScope.launch {
            while (isRunning) {
                kotlinx.coroutines.delay(1000)
                if (::udpListener.isInitialized) {
                    val received = udpListener.framesReceived
                    val sent = udpListener.repliesSent
                    // Publish for the activity to poll, and push to it too.
                    framesReceived = received
                    repliesSent = sent
                    onFrameCountUpdated?.invoke(received, sent)
                }
                publishMeshStats()
            }
        }
    }

    /**
     * Publishes the SDK's relay statistics.
     *
     * stats() throws when the engine is not initialised yet, so failures are
     * swallowed: the counters are informational.
     */
    private fun publishMeshStats() {
        try {
            val s = BridgewiseMesh.stats()
            relayedFrames = s.relayed
            meshPeers = s.peers
            uploadedFrames = s.uploaded
        } catch (_: Exception) {
            // Engine not ready yet — keep the previous values.
        }
    }

    private fun reportStatus(status: String) {
        Log.d(TAG, "Status: $status")
        onStatusChanged?.invoke(status)
    }

    // -------------------------------------------------------------------------
    // Notification (required for foreground service)
    // -------------------------------------------------------------------------

    private fun createNotificationChannel() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val channel = NotificationChannel(
                CHANNEL_ID,
                "QNX Mesh Bridge",
                NotificationManager.IMPORTANCE_LOW
            ).apply {
                description = "Shows when the QNX mesh bridge is active"
            }
            val manager = getSystemService(NotificationManager::class.java)
            manager.createNotificationChannel(channel)
        }
    }

    private fun buildNotification(text: String): Notification {
        return NotificationCompat.Builder(this, CHANNEL_ID)
            .setContentTitle("QNX Mesh Companion")
            .setContentText(text)
            .setSmallIcon(android.R.drawable.ic_dialog_info)
            .setOngoing(true)
            .build()
    }

    private fun updateNotification(text: String) {
        val manager = getSystemService(NotificationManager::class.java)
        manager.notify(NOTIFICATION_ID, buildNotification(text))
    }

}
