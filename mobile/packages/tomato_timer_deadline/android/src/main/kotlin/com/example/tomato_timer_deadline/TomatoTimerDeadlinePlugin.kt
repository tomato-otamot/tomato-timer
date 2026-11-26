package com.example.tomato_timer_deadline

import android.app.AlarmManager
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.os.Build
import io.flutter.embedding.engine.plugins.FlutterPlugin
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel

private const val deadlinePrefs = "tomato_timer_deadline"
private const val deadlineKey = "end_at_millis"
private const val blockerPrefs = "app_blocker_prefs"
private const val dismissAction = "com.khanhtq.app_blocker.DISMISS_BLOCK_SCREEN"

private fun deadlineIntent(context: Context, endAt: Long = 0): PendingIntent = PendingIntent.getBroadcast(
    context,
    74291,
    Intent(context, TimerDeadlineReceiver::class.java).putExtra(deadlineKey, endAt),
    PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
)

private fun unblock(context: Context) {
    context.getSharedPreferences(blockerPrefs, Context.MODE_PRIVATE).edit()
        .putBoolean("is_blocking", false)
        .putBoolean("block_all", false)
        .putStringSet("blocked_apps", emptySet())
        .apply()
    context.getSharedPreferences(deadlinePrefs, Context.MODE_PRIVATE).edit().remove(deadlineKey).apply()
    context.sendBroadcast(Intent(dismissAction).setPackage(context.packageName))
}

private fun cancel(context: Context, clearBlocking: Boolean) {
    (context.getSystemService(Context.ALARM_SERVICE) as AlarmManager).cancel(deadlineIntent(context))
    if (clearBlocking) unblock(context)
    else context.getSharedPreferences(deadlinePrefs, Context.MODE_PRIVATE).edit().remove(deadlineKey).apply()
}

private fun schedule(context: Context, endAt: Long) {
    cancel(context, clearBlocking = false)
    if (endAt <= System.currentTimeMillis()) {
        unblock(context)
        return
    }
    context.getSharedPreferences(deadlinePrefs, Context.MODE_PRIVATE).edit().putLong(deadlineKey, endAt).apply()
    val alarms = context.getSystemService(Context.ALARM_SERVICE) as AlarmManager
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S || alarms.canScheduleExactAlarms()) {
        alarms.setExactAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, endAt, deadlineIntent(context, endAt))
    } else {
        alarms.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, endAt, deadlineIntent(context, endAt))
    }
}

class TomatoTimerDeadlinePlugin : FlutterPlugin, MethodChannel.MethodCallHandler {
    private lateinit var context: Context
    private lateinit var channel: MethodChannel

    override fun onAttachedToEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        context = binding.applicationContext
        channel = MethodChannel(binding.binaryMessenger, "tomato/timer_deadline")
        channel.setMethodCallHandler(this)
    }

    override fun onMethodCall(call: MethodCall, result: MethodChannel.Result) {
        when (call.method) {
            "schedule" -> {
                val endAt = call.argument<Number>("endAtMillis")?.toLong()
                if (endAt == null) result.error("invalid-deadline", "Missing deadline", null)
                else {
                    schedule(context, endAt)
                    result.success(null)
                }
            }
            "cancel" -> {
                cancel(context, clearBlocking = true)
                result.success(null)
            }
            else -> result.notImplemented()
        }
    }

    override fun onDetachedFromEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        channel.setMethodCallHandler(null)
    }
}

class TimerDeadlineReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val expected = intent.getLongExtra(deadlineKey, 0)
        val saved = context.getSharedPreferences(deadlinePrefs, Context.MODE_PRIVATE)
            .getLong(deadlineKey, 0)
        if (expected > 0 && expected == saved && System.currentTimeMillis() >= expected) {
            unblock(context)
        }
    }
}

class TimerDeadlineBootReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != Intent.ACTION_BOOT_COMPLETED) return
        val endAt = context.getSharedPreferences(deadlinePrefs, Context.MODE_PRIVATE)
            .getLong(deadlineKey, 0)
        if (endAt > 0) schedule(context, endAt)
    }
}
