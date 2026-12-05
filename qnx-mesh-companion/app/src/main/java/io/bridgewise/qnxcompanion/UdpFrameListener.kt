package io.bridgewise.qnxcompanion

import android.util.Log
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress

/**
 * Listens on a UDP port for sealed Bridgewise Mesh v2 frames sent by qnx-mesh-bridge.
 *
 * The QNX host utility encodes sensor telemetry into routed frames (56-byte header +
 * 8-byte dest_id + ECIES envelope + 64-byte ECDSA signature) and sends them as raw
 * UDP datagrams to this phone's IP on [port]. Each datagram is one complete mesh frame.
 *
 * Received frames are passed to [onFrameReceived] for injection into the mesh via the SDK.
 * When the mesh produces a reply, [onReplyReady] sends it back to the bridge over UDP.
 */
class UdpFrameListener(
    private val port: Int = 9876,
    private val onFrameReceived: suspend (frameBytes: ByteArray, senderAddress: InetAddress, senderPort: Int) -> Unit
) {
    companion object {
        private const val TAG = "UdpFrameListener"
        // Max mesh frame size per protocol spec (mesh-sdk/docs/DESIGN.md)
        private const val MAX_FRAME_SIZE = 4096
    }

    private var socket: DatagramSocket? = null
    private var listenJob: Job? = null
    private val scope = CoroutineScope(Dispatchers.IO)

    @Volatile
    var isListening: Boolean = false
        private set

    /** Counters exposed to the UI */
    @Volatile var framesReceived: Int = 0; private set
    @Volatile var repliesSent: Int = 0; private set

    /**
     * Start listening for UDP frames. Runs in a coroutine on Dispatchers.IO.
     * The socket binds to all interfaces on [port] so the QNX bridge can reach us
     * regardless of which network interface the phone uses.
     */
    fun start() {
        if (isListening) return

        listenJob = scope.launch {
            try {
                socket = DatagramSocket(port).also { sock ->
                    sock.reuseAddress = true
                    sock.broadcast = true
                }
                isListening = true
                Log.i(TAG, "Listening for QNX mesh frames on UDP port $port")

                val buffer = ByteArray(MAX_FRAME_SIZE)

                while (isActive) {
                    val packet = DatagramPacket(buffer, buffer.size)
                    try {
                        socket?.receive(packet) ?: break

                        // Extract only the received bytes (not the full buffer)
                        val frameBytes = ByteArray(packet.length)
                        System.arraycopy(packet.data, packet.offset, frameBytes, 0, packet.length)

                        framesReceived++
                        Log.d(TAG, "Received frame #${framesReceived}: ${packet.length} bytes from ${packet.address.hostAddress}:${packet.port}")

                        // Pass to the mesh bridge service for SDK injection
                        onFrameReceived(frameBytes, packet.address, packet.port)

                    } catch (e: Exception) {
                        if (isActive) {
                            Log.e(TAG, "Error receiving packet", e)
                        }
                    }
                }
            } catch (e: Exception) {
                Log.e(TAG, "Failed to start UDP listener", e)
            } finally {
                isListening = false
            }
        }
    }

    /**
     * Send a reply frame back to the QNX bridge via UDP.
     * Called when the mesh SDK delivers a reply for a previously submitted frame.
     *
     * @param replyBytes The sealed reply frame from the mesh
     * @param targetAddress The QNX bridge's IP address (from the original packet)
     * @param targetPort The QNX bridge's source port (from the original packet)
     */
    suspend fun sendReply(replyBytes: ByteArray, targetAddress: InetAddress, targetPort: Int) {
        withContext(Dispatchers.IO) {
            try {
                val packet = DatagramPacket(replyBytes, replyBytes.size, targetAddress, targetPort)
                socket?.send(packet)
                repliesSent++
                Log.d(TAG, "Sent reply #$repliesSent: ${replyBytes.size} bytes to ${targetAddress.hostAddress}:$targetPort")
            } catch (e: Exception) {
                Log.e(TAG, "Failed to send reply", e)
            }
        }
    }

    /** Stop listening and release the socket. */
    fun stop() {
        listenJob?.cancel()
        listenJob = null
        try {
            socket?.close()
        } catch (_: Exception) {}
        socket = null
        isListening = false
        Log.i(TAG, "UDP listener stopped. Total frames received: $framesReceived, replies sent: $repliesSent")
    }

    fun resetCounters() {
        framesReceived = 0
        repliesSent = 0
    }
}
