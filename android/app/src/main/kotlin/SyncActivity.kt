package io.github.ccjake.morekeyboard

import android.app.Activity
import android.app.AlertDialog
import android.app.Dialog
import android.os.Bundle
import android.util.TypedValue
import android.view.Gravity
import android.view.ViewGroup
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast

class SyncActivity : Activity(), ClipboardSync.Observer {
    private lateinit var root: LinearLayout
    private lateinit var devices: LinearLayout
    private lateinit var enableSwitch: Switch
    private lateinit var imagesSwitch: Switch
    private lateinit var wordsSwitch: Switch
    private lateinit var nameView: TextView
    private lateinit var statusView: TextView
    private var pairDialog: Dialog? = null
    private var filling = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        ClipboardSync.open(this)
        val pad = (16 * resources.displayMetrics.density).toInt()
        root = LinearLayout(this)
        root.orientation = LinearLayout.VERTICAL
        root.setPadding(pad, pad, pad, pad)

        enableSwitch = Switch(this)
        enableSwitch.text = getString(R.string.sync_enable)
        enableSwitch.setOnCheckedChangeListener { _, checked ->
            if (!filling) ClipboardSync.enabled = checked
        }
        root.addView(enableSwitch)

        imagesSwitch = Switch(this)
        imagesSwitch.text = getString(R.string.sync_images)
        imagesSwitch.setOnCheckedChangeListener { _, checked ->
            if (!filling) ClipboardSync.syncImages = checked
        }
        root.addView(imagesSwitch)
        val imagesNote = TextView(this)
        imagesNote.text = getString(R.string.sync_images_note)
        root.addView(imagesNote)

        wordsSwitch = Switch(this)
        wordsSwitch.text = getString(R.string.sync_words)
        wordsSwitch.setOnCheckedChangeListener { _, checked ->
            if (!filling) ClipboardSync.syncWords = checked
        }
        root.addView(wordsSwitch)
        val wordsNote = TextView(this)
        wordsNote.text = getString(R.string.sync_words_note)
        root.addView(wordsNote)

        nameView = TextView(this)
        nameView.setPadding(0, pad, 0, 0)
        root.addView(nameView)

        statusView = TextView(this)
        root.addView(statusView)

        val note = TextView(this)
        note.text = getString(R.string.sync_note)
        note.setPadding(0, pad, 0, pad)
        root.addView(note)

        devices = LinearLayout(this)
        devices.orientation = LinearLayout.VERTICAL
        root.addView(devices)

        val scroll = ScrollView(this)
        scroll.fitsSystemWindows = true
        scroll.addView(root)
        setContentView(scroll)
    }

    override fun onStart() {
        super.onStart()
        ClipboardSync.observe(this)
        refresh()
    }

    override fun onResume() {
        super.onResume()
        refresh()
    }

    override fun onStop() {
        if (!isChangingConfigurations) {
            ClipboardSync.allowPairing(false)
            ClipboardSync.forget(this)
        }
        super.onStop()
    }

    override fun onDestroy() {
        pairDialog?.setOnDismissListener(null)
        pairDialog?.dismiss()
        pairDialog = null
        ClipboardSync.forget(this)
        super.onDestroy()
    }

    override fun onSyncChanged() {
        refresh()
    }

    private fun refresh() {
        if (!::root.isInitialized) return
        filling = true
        enableSwitch.isChecked = ClipboardSync.enabled
        imagesSwitch.isChecked = ClipboardSync.syncImages
        wordsSwitch.isChecked = ClipboardSync.syncWords
        filling = false
        nameView.text = getString(R.string.sync_device_name, ClipboardSync.selfName)
        statusView.text = when {
            !ClipboardSync.storeOk -> getString(R.string.sync_store_bad)
            ClipboardSync.enabled && !ClipboardSync.running -> getString(R.string.sync_start_failed)
            ClipboardSync.running -> getString(R.string.sync_on)
            else -> getString(R.string.sync_off)
        }

        devices.removeAllViews()

        val pairedTitle = TextView(this)
        pairedTitle.text = getString(R.string.sync_paired)
        pairedTitle.setPadding(0, pad(), 0, 0)
        devices.addView(pairedTitle)
        val members = ClipboardSync.members()
        for (item in members) {
            val row = LinearLayout(this)
            row.orientation = LinearLayout.HORIZONTAL
            row.gravity = Gravity.CENTER_VERTICAL
            val label = TextView(this)
            val state = getString(if (item.connected) R.string.sync_connected else R.string.sync_disconnected)
            label.text = displayName(item.device) + state
            label.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            val remove = Button(this)
            remove.text = getString(R.string.sync_unpair)
            remove.setOnClickListener { confirmRemove(item.device) }
            row.addView(label)
            row.addView(remove)
            devices.addView(row)
        }
        if (members.isNotEmpty()) {
            val leave = Button(this)
            leave.text = getString(R.string.sync_leave)
            leave.setOnClickListener { confirmLeave() }
            devices.addView(leave)
        }

        val foundTitle = TextView(this)
        foundTitle.text = getString(R.string.sync_found)
        foundTitle.setPadding(0, pad(), 0, 0)
        devices.addView(foundTitle)
        for (device in ClipboardSync.foundDevices()) {
            val row = LinearLayout(this)
            row.orientation = LinearLayout.HORIZONTAL
            row.gravity = Gravity.CENTER_VERTICAL
            val label = TextView(this)
            label.text = displayName(device.device)
            label.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            val pair = Button(this)
            pair.text = getString(R.string.sync_pair)
            pair.isEnabled = ClipboardSync.running
            pair.setOnClickListener {
                if (ClipboardSync.pair(device) == 0L) {
                    Toast.makeText(this, R.string.sync_busy, Toast.LENGTH_SHORT).show()
                }
            }
            row.addView(label)
            row.addView(pair)
            devices.addView(row)
        }

        val allow = Button(this)
        allow.text = getString(R.string.sync_allow)
        allow.isEnabled = ClipboardSync.running
        allow.setOnClickListener {
            ClipboardSync.allowPairing(true)
            Toast.makeText(this, R.string.sync_allow_on, Toast.LENGTH_SHORT).show()
        }
        devices.addView(allow)

        showPairing()
        val result = ClipboardSync.pairingResult
        if (result != null && ClipboardSync.pairingState == null) {
            Toast.makeText(
                this,
                if (result) R.string.sync_pair_ok else R.string.sync_pair_fail,
                Toast.LENGTH_LONG,
            ).show()
            ClipboardSync.clearResult()
        }
    }

    private fun showPairing() {
        val state = ClipboardSync.pairingState
        if (state == null) {
            pairDialog?.setOnDismissListener(null)
            pairDialog?.dismiss()
            pairDialog = null
            return
        }
        val existing = pairDialog
        if (existing != null && existing.isShowing) {
            updatePairDialog(existing, state)
            return
        }
        val dialog = Dialog(this)
        dialog.setCanceledOnTouchOutside(false)
        dialog.setTitle(R.string.sync_pair_title)
        val box = LinearLayout(this)
        box.orientation = LinearLayout.VERTICAL
        val pad = pad()
        box.setPadding(pad, pad, pad, pad)
        val peer = TextView(this)
        peer.id = ID_PEER
        peer.gravity = Gravity.CENTER
        box.addView(peer)
        val code = TextView(this)
        code.id = ID_CODE
        code.gravity = Gravity.CENTER
        code.setTextAppearance(android.R.style.TextAppearance_DeviceDefault_Large)
        code.setTextSize(TypedValue.COMPLEX_UNIT_SP, 36f)
        box.addView(code)
        val ask = TextView(this)
        ask.id = ID_ASK
        ask.gravity = Gravity.CENTER
        box.addView(ask)
        val group = TextView(this)
        group.id = ID_GROUP
        group.gravity = Gravity.CENTER
        group.text = getString(R.string.sync_pair_group)
        box.addView(group)
        val buttons = LinearLayout(this)
        buttons.orientation = LinearLayout.HORIZONTAL
        val same = Button(this)
        same.id = ID_SAME
        same.text = getString(R.string.sync_pair_same)
        same.setOnClickListener { ClipboardSync.answer(true) }
        val diff = Button(this)
        diff.id = ID_DIFF
        diff.text = getString(R.string.sync_pair_diff)
        diff.setOnClickListener { ClipboardSync.answer(false) }
        buttons.addView(same, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        buttons.addView(diff, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        box.addView(buttons)
        dialog.setContentView(box)
        dialog.setOnCancelListener { ClipboardSync.answer(false) }
        dialog.setOnDismissListener {
            if (pairDialog === dialog && ClipboardSync.pairingState?.answered != true) {
                if (!isChangingConfigurations) ClipboardSync.answer(false)
            }
            if (pairDialog === dialog) pairDialog = null
        }
        pairDialog = dialog
        updatePairDialog(dialog, state)
        dialog.show()
    }

    private fun updatePairDialog(dialog: Dialog, state: ClipboardSync.Pairing) {
        dialog.findViewById<TextView>(ID_PEER).text = getString(R.string.sync_pair_peer, displayName(state.peer))
        dialog.findViewById<TextView>(ID_CODE).text = formatCode(state.code)
        val ask = dialog.findViewById<TextView>(ID_ASK)
        val same = dialog.findViewById<Button>(ID_SAME)
        val diff = dialog.findViewById<Button>(ID_DIFF)
        if (state.answered) {
            ask.text = getString(R.string.sync_pair_wait)
            same.isEnabled = false
            diff.isEnabled = false
        } else {
            ask.text = getString(R.string.sync_pair_ask)
            same.isEnabled = true
            diff.isEnabled = true
        }
    }

    private fun confirmRemove(device: SyncDevice) {
        AlertDialog.Builder(this)
            .setMessage(getString(R.string.sync_unpair_ask, displayName(device)))
            .setPositiveButton(R.string.sync_unpair) { _, _ -> ClipboardSync.remove(device.id) }
            .setNegativeButton(R.string.sync_cancel, null)
            .show()
    }

    private fun confirmLeave() {
        if (!ClipboardSync.running) {
            Toast.makeText(this, R.string.sync_leave_need_sync, Toast.LENGTH_LONG).show()
            return
        }
        AlertDialog.Builder(this)
            .setMessage(getString(R.string.sync_leave_ask))
            .setPositiveButton(R.string.sync_leave) { _, _ ->
                if (!ClipboardSync.leave()) {
                    Toast.makeText(this, R.string.sync_leave_need_sync, Toast.LENGTH_LONG).show()
                }
            }
            .setNegativeButton(R.string.sync_cancel, null)
            .show()
    }

    private fun displayName(device: SyncDevice): String {
        if (device.name.isNotEmpty()) return device.name
        return if (device.id.length >= 8) device.id.substring(0, 8) else device.id
    }

    private fun formatCode(code: String): String {
        return if (code.length == 6) code.substring(0, 3) + " " + code.substring(3) else code
    }

    private fun pad(): Int = (16 * resources.displayMetrics.density).toInt()

    private companion object {
        const val ID_PEER = 1
        const val ID_CODE = 2
        const val ID_ASK = 3
        const val ID_SAME = 4
        const val ID_DIFF = 5
        const val ID_GROUP = 6
    }
}
