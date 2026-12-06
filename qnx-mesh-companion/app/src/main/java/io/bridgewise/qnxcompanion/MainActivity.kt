package io.bridgewise.qnxcompanion

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.widget.Button
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat

/**
 * Main UI for the QNX Mesh Companion app.
 *
 * Shows bridge status, frame counters, and start/stop controls.
 * Binds to [MeshBridgeService] which runs as a foreground service
 * listening for UDP frames from qnx-mesh-bridge on port 9876.
 */
class MainActivity : AppCompatActivity() {

    private lateinit var btnStart: Button
    private lateinit var btnStop: Button
    private lateinit var tvStatus: TextView
    private lateinit var tvFramesReceived: TextView
    private lateinit var tvRepliesSent: TextView

    private val permissionRequestCode = 1001

    private val requiredPermissions: Array<String>
        get() {
            val perms = mutableListOf(
                Manifest.permission.INTERNET,
                Manifest.permission.ACCESS_FINE_LOCATION,
                Manifest.permission.ACCESS_COARSE_LOCATION,
            )
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                perms += Manifest.permission.BLUETOOTH_SCAN
                perms += Manifest.permission.BLUETOOTH_ADVERTISE
                perms += Manifest.permission.BLUETOOTH_CONNECT
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                perms += Manifest.permission.POST_NOTIFICATIONS
            }
            return perms.toTypedArray()
        }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        btnStart = findViewById(R.id.btnStart)
        btnStop = findViewById(R.id.btnStop)
        tvStatus = findViewById(R.id.tvStatus)
        tvFramesReceived = findViewById(R.id.tvFramesReceived)
        tvRepliesSent = findViewById(R.id.tvRepliesSent)

        btnStart.setOnClickListener { startBridge() }
        btnStop.setOnClickListener { stopBridge() }

        updateUi(false)
        requestNeededPermissions()
    }

    override fun onResume() {
        super.onResume()
        // Register the service callbacks. Without this the dashboard stays at 0
        // forever: the service pushes counters and status into these static
        // fields and nothing else reads them.
        MeshBridgeService.onStatusChanged = { status ->
            runOnUiThread { tvStatus.text = "Status: $status" }
        }
        MeshBridgeService.onFrameCountUpdated = { received, sent ->
            runOnUiThread {
                tvFramesReceived.text = "Frames received: $received"
                tvRepliesSent.text = "Replies sent: $sent"
            }
        }
    }

    override fun onPause() {
        super.onPause()
        // Release the callbacks so a destroyed activity is never updated.
        MeshBridgeService.onStatusChanged = null
        MeshBridgeService.onFrameCountUpdated = null
    }

    private fun startBridge() {
        if (!hasPermissions()) {
            requestNeededPermissions()
            return
        }

        val intent = Intent(this, MeshBridgeService::class.java).apply {
            action = MeshBridgeService.Actions.ACTION_START
        }

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            startForegroundService(intent)
        } else {
            startService(intent)
        }

        updateUi(true)
        tvStatus.text = "Status: Bridge running — listening on UDP :9876"
    }

    private fun stopBridge() {
        val intent = Intent(this, MeshBridgeService::class.java).apply {
            action = MeshBridgeService.Actions.ACTION_STOP
        }
        startService(intent)
        updateUi(false)
        tvStatus.text = "Status: Stopped"
    }

    private fun updateUi(running: Boolean) {
        btnStart.isEnabled = !running
        btnStop.isEnabled = running
    }

    // -------------------------------------------------------------------------
    // Permissions
    // -------------------------------------------------------------------------

    private fun hasPermissions(): Boolean {
        return requiredPermissions.all {
            ContextCompat.checkSelfPermission(this, it) == PackageManager.PERMISSION_GRANTED
        }
    }

    private fun requestNeededPermissions() {
        val missing = requiredPermissions.filter {
            ContextCompat.checkSelfPermission(this, it) != PackageManager.PERMISSION_GRANTED
        }
        if (missing.isNotEmpty()) {
            ActivityCompat.requestPermissions(this, missing.toTypedArray(), permissionRequestCode)
        }
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == permissionRequestCode) {
            val denied = permissions.zip(grantResults.toList())
                .filter { it.second != PackageManager.PERMISSION_GRANTED }
                .map { it.first }
            if (denied.isNotEmpty()) {
                tvStatus.text = "Status: Permissions denied — ${denied.last().substringAfterLast(".")}"
            } else {
                tvStatus.text = "Status: Ready — tap Start Bridge"
            }
        }
    }
}
