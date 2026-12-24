package com.aurea.aurea.mcp

import android.app.Application
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.os.SystemClock
import android.util.Log
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat
import com.aurea.aurea.AureaApplication
import com.aurea.aurea.MainActivity
import com.aurea.aurea.R
import com.aurea.aurea.state.ExportForegroundService
import com.aurea.aurea.ui.i18n.AppText
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/**
 * AureaMCP fora do app (18/11/2026): o serviço em primeiro plano que mantém o
 * processo — e com ele a conexão do [AureaMcp] e o motor do editor — de pé com a
 * pessoa em outro app ou com a tela apagada.
 *
 * - Começa com o app na frente (AureaMCP ligado + "Continuar fora do app") ou por
 *   um push do FCM de prioridade alta ([McpPushService]; o Android isenta esse
 *   caso da regra de não começar serviço do segundo plano).
 * - Tipos: os mesmos do export ([ExportForegroundService.foregroundTypes]):
 *   mediaProcessing e, recusado, dataSync no Android 15+; dataSync no 10–14.
 *   O Android 15+ dá ~6 h por dia a cada tipo em segundo plano: o serviço sai
 *   sozinho um pouco antes ([AgentTimeBudget]) e avisa (abrir o Aurea zera a conta).
 *   O [onTimeout] do sistema fica de reserva: ele chega pela thread principal e,
 *   com ela ocupada por alguns segundos, o Android derrubava o app.
 * - Wake lock parcial enquanto uma chamada roda ([callStarted]/[callEnded]) e por
 *   alguns minutos depois da última ([keepAwake]): sem ele a CPU dormia entre duas
 *   chamadas, a conexão caía e o agente parava ao sair do app (07/12/2026).
 * - Notificação fixa com Pausar e Parar; aprovações fora da tela chegam como
 *   notificação com Aprovar/Recusar ([McpActionReceiver]).
 *
 * Só Android: o PC não compila este arquivo (desktop/build.gradle.kts).
 */
class McpAgentService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private var budgetWatch: Job? = null
    @Volatile private var runningType = 0

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        // O STOP chega por startService (o serviço já está de pé): sai direto.
        if (intent?.action == ACTION_STOP) {
            leave()
            return START_NOT_STICKY
        }
        // startForegroundService exige o startForeground mesmo quando o serviço vai sair
        // logo (desligado nos ajustes): sem ele o Android derruba o app.
        if (McpAgentHub.foreground) budget.reset()
        val types = ExportForegroundService.foregroundTypes(Build.VERSION.SDK_INT)
        val now = SystemClock.elapsedRealtime()
        // Tipo com o tempo do dia gasto fica de fora; com todos gastos, o sistema decide.
        val started = types.filter { budget.allows(it, now) }.ifEmpty { types }.any { type ->
            runCatching {
                // A chamada da plataforma, direto (o ServiceCompat não conhece o mediaProcessing; ver o export).
                if (Build.VERSION.SDK_INT >= 29) startForeground(NOTIFICATION_ID, notification(this), type)
                else startForeground(NOTIFICATION_ID, notification(this))
                runningType = type
            }.onFailure { Log.w(TAG, "foreground type $type refused", it) }.isSuccess
        }
        if (!started) {
            // Recusado (segundo plano sem isenção, cota do dia esgotada): sem serviço o
            // processo congela; o relay põe as chamadas na fila e o push tenta de novo.
            leave()
            return START_NOT_STICKY
        }
        if (!AureaMcp.keepWorkingIn(this)) {
            leave()
            return START_NOT_STICKY
        }
        McpAgentHub.markServiceRunning(true)
        watchBudget()
        ensureClient(application)
        return START_NOT_STICKY
    }

    /** Android 15+: conta o tempo fora da tela e sai antes do limite, sem depender da thread principal. */
    private fun watchBudget() {
        if (Build.VERSION.SDK_INT < 35 || budgetWatch?.isActive == true) return
        budgetWatch = scope.launch {
            // uptimeMillis: o relógio que o Android usa para esse limite (parado com a CPU dormindo).
            var last = SystemClock.uptimeMillis()
            while (isActive) {
                delay(BUDGET_TICK_MS)
                val now = SystemClock.uptimeMillis()
                val passed = now - last
                last = now
                if (McpAgentHub.foreground) budget.reset()
                else if (budget.spend(runningType, passed, SystemClock.elapsedRealtime())) {
                    Log.w(TAG, "agent service leaving before the daily limit (type $runningType)")
                    leaveOnTime()
                    break
                }
            }
        }
    }

    /** Android 15+: a cota diária do tipo acabou. Sai já (o sistema exige) e só depois avisa. */
    override fun onTimeout(startId: Int, fgsType: Int) {
        Log.w(TAG, "agent service timeout (type $fgsType)")
        budget.exhaust(fgsType, SystemClock.elapsedRealtime())
        leaveOnTime()
    }

    /** Sai do primeiro plano primeiro e avisa depois. Pode rodar em qualquer thread. */
    private fun leaveOnTime() {
        runCatching { ServiceCompat.stopForeground(this, ServiceCompat.STOP_FOREGROUND_REMOVE) }
        stopSelf()
        runCatching {
            if (canNotify(this)) NotificationManagerCompat.from(this).notify(TIMEOUT_ID, infoNotification(this,
                AppText.get(this, R.string.mcp_bg_timeout_title), AppText.get(this, R.string.mcp_bg_timeout_text)))
        }
        // O resto (wake lock, estado do serviço) sai no onDestroy, na thread principal.
    }

    override fun onDestroy() {
        scope.cancel()
        releaseWake()
        releaseSession()
        McpAgentHub.markServiceRunning(false)
        super.onDestroy()
    }

    private fun leave() {
        releaseSession()
        runCatching { ServiceCompat.stopForeground(this, ServiceCompat.STOP_FOREGROUND_REMOVE) }
        stopSelf()
        McpAgentHub.markServiceRunning(false)
    }

    companion object {
        private const val TAG = "AureaMcpService"
        private const val CHANNEL = "aurea_mcp_agent"
        private const val CHANNEL_CONFIRM = "aurea_mcp_confirm"
        private const val NOTIFICATION_ID = 0x4D01
        private const val TIMEOUT_ID = 0x4D02
        private const val WAKE_ID = 0x4D03
        private const val CONFIRM_BASE = 0x4E00
        const val ACTION_STOP = "com.aurea.aurea.mcp.STOP_SERVICE"
        /** Teto do wake lock de uma chamada (o relay desiste em 45–95 s; folga para export/import longos). */
        private const val WAKE_MAX_MS = 10L * 60 * 1000
        private const val BUDGET_TICK_MS = 5L * 60 * 1000

        /** Do processo: um push pode subir o serviço de novo no mesmo dia. */
        private val budget = AgentTimeBudget()

        private var wake: PowerManager.WakeLock? = null
        private var session: PowerManager.WakeLock? = null
        private var calls = 0

        /** Liga (app na frente, ou o push do FCM). Falha em silêncio: o relay continua com a fila. */
        fun start(context: Context): Boolean = runCatching {
            ContextCompat.startForegroundService(context.applicationContext, Intent(context.applicationContext, McpAgentService::class.java))
            true
        }.getOrElse { Log.w(TAG, "could not start agent service", it); false }

        fun stop(context: Context) {
            val app = context.applicationContext
            if (!McpAgentHub.serviceRunning) return
            runCatching { app.startService(Intent(app, McpAgentService::class.java).setAction(ACTION_STOP)) }
                .onFailure { runCatching { app.stopService(Intent(app, McpAgentService::class.java)) } }
        }

        /** O editor (e com ele o AureaMCP) existe e está conectando, mesmo sem tela. */
        fun ensureClient(app: Application) {
            val store = (app as? AureaApplication)?.editorStore() ?: return
            val mcp = store.mcp
            if (!McpAgentHub.foreground) store.agentTouch()
            mcp.reconnectIfStale()
        }

        /** Segura a CPU por [ms] a partir de agora (renova a cada chamada; solta sozinho). */
        @Synchronized fun keepAwake(context: Context, ms: Long) {
            runCatching {
                val lock = session ?: (context.getSystemService(Context.POWER_SERVICE) as PowerManager)
                    .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "aurea:mcp-session").apply { setReferenceCounted(false) }.also { session = it }
                lock.acquire(ms)
            }.onFailure { Log.w(TAG, "session wake lock unavailable", it) }
        }

        @Synchronized private fun releaseSession() {
            runCatching { session?.let { if (it.isHeld) it.release() } }
            session = null
        }

        @Synchronized fun callStarted(context: Context) {
            calls++
            if (wake?.isHeld == true) return
            runCatching {
                wake = (context.getSystemService(Context.POWER_SERVICE) as PowerManager)
                    .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "aurea:mcp-call").apply {
                        setReferenceCounted(false)
                        acquire(WAKE_MAX_MS)
                    }
            }.onFailure { Log.w(TAG, "wake lock unavailable", it) }
        }

        @Synchronized fun callEnded() {
            calls = (calls - 1).coerceAtLeast(0)
            if (calls == 0) releaseWake()
        }

        @Synchronized private fun releaseWake() {
            runCatching { wake?.let { if (it.isHeld) it.release() } }
            wake = null
            calls = 0
        }

        fun canNotify(context: Context): Boolean =
            NotificationManagerCompat.from(context).areNotificationsEnabled() &&
                (Build.VERSION.SDK_INT < 33 || ContextCompat.checkSelfPermission(context, "android.permission.POST_NOTIFICATIONS") == PackageManager.PERMISSION_GRANTED)

        private fun ensureChannels(context: Context) {
            if (Build.VERSION.SDK_INT < 26) return
            val m = context.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
            if (m.getNotificationChannel(CHANNEL) == null) m.createNotificationChannel(
                NotificationChannel(CHANNEL, AppText.get(context, R.string.mcp_bg_channel), NotificationManager.IMPORTANCE_LOW))
            if (m.getNotificationChannel(CHANNEL_CONFIRM) == null) m.createNotificationChannel(
                NotificationChannel(CHANNEL_CONFIRM, AppText.get(context, R.string.mcp_bg_channel_confirm), NotificationManager.IMPORTANCE_HIGH))
        }

        private fun openApp(context: Context, request: Int = 0): PendingIntent = PendingIntent.getActivity(context, request,
            Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE)

        private fun action(context: Context, action: String, request: Int, id: Long = 0): PendingIntent = PendingIntent.getBroadcast(context, request,
            Intent(context, McpActionReceiver::class.java).setAction(action)
                .setData(android.net.Uri.parse("aurea-mcp-action://request/$id"))
                .putExtra(McpActionReceiver.EXTRA_ID, id),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE)

        private fun notification(context: Context): Notification {
            ensureChannels(context)
            val text = AppText.get(context, R.string.mcp_bg_notification_text)
            return NotificationCompat.Builder(context, CHANNEL)
                .setSmallIcon(R.drawable.ic_launcher_monochrome)
                .setContentTitle(AppText.get(context, R.string.mcp_bg_notification_title))
                .setContentText(text)
                .setStyle(NotificationCompat.BigTextStyle().bigText(text))
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setSilent(true)
                .setContentIntent(openApp(context))
                .addAction(0, AppText.get(context, R.string.mcp_bg_action_pause), action(context, McpActionReceiver.ACTION_PAUSE, 1))
                .addAction(0, AppText.get(context, R.string.mcp_bg_action_stop), action(context, McpActionReceiver.ACTION_STOP, 2))
                .setForegroundServiceBehavior(NotificationCompat.FOREGROUND_SERVICE_IMMEDIATE)
                .build()
        }

        private fun infoNotification(context: Context, title: String, text: String): Notification {
            ensureChannels(context)
            return NotificationCompat.Builder(context, CHANNEL_CONFIRM)
                .setSmallIcon(R.drawable.ic_launcher_monochrome)
                .setContentTitle(title)
                .setContentText(text)
                .setStyle(NotificationCompat.BigTextStyle().bigText(text))
                .setAutoCancel(true)
                .setContentIntent(openApp(context, 3))
                .build()
        }

        /** O push chegou mas o Android não deixou subir o serviço: um aviso que abre o app (como no iOS). */
        fun notifyWakeFallback(context: Context) {
            if (!canNotify(context)) return
            runCatching {
                NotificationManagerCompat.from(context).notify(WAKE_ID, infoNotification(context,
                    AppText.get(context, R.string.mcp_bg_wake_title), AppText.get(context, R.string.mcp_bg_wake_text)))
            }
        }

        fun showConfirm(context: Context, id: Long, tool: String, agent: String, detail: String): Boolean {
            if (!canNotify(context)) return false
            ensureChannels(context)
            val body = if (tool == "delete_project") AppText.get(context, R.string.mcp_confirm_delete, detail)
                else AppText.get(context, R.string.mcp_confirm_edit, tool) + if (detail.isNotBlank()) "\n" + detail.take(200) else ""
            val n = NotificationCompat.Builder(context, CHANNEL_CONFIRM)
                .setSmallIcon(R.drawable.ic_launcher_monochrome)
                .setContentTitle(AppText.get(context, R.string.mcp_confirm_title, agent))
                .setContentText(body)
                .setStyle(NotificationCompat.BigTextStyle().bigText(body))
                .setCategory(NotificationCompat.CATEGORY_REMINDER)
                .setPriority(NotificationCompat.PRIORITY_HIGH)
                .setAutoCancel(true)
                .setTimeoutAfter(90_000)
                .setContentIntent(openApp(context, 4))
                .addAction(0, AppText.get(context, R.string.mcp_approve), action(context, McpActionReceiver.ACTION_APPROVE, (id * 2).toInt(), id))
                .addAction(0, AppText.get(context, R.string.mcp_deny), action(context, McpActionReceiver.ACTION_DENY, (id * 2 + 1).toInt(), id))
                .build()
            return runCatching { NotificationManagerCompat.from(context).notify("mcp-confirm-$id", CONFIRM_BASE, n); true }.getOrDefault(false)
        }

        fun clearConfirm(context: Context, id: Long) {
            runCatching { NotificationManagerCompat.from(context).cancel("mcp-confirm-$id", CONFIRM_BASE) }
        }
    }
}

/**
 * Quanto cada tipo de serviço em primeiro plano já rodou fora da tela. O Android 15+
 * dá 6 h por dia a cada tipo e zera quando a pessoa abre o app; aqui o teto é menor
 * para o serviço sair antes do aviso do sistema.
 */
internal class AgentTimeBudget(private val limitMs: Long = (5 * 60 + 45) * 60_000L) {
    private class Use(val since: Long) { var spent = 0L }
    private val used = HashMap<Int, Use>()

    private fun of(type: Int, now: Long): Use {
        val u = used[type]
        return if (u == null || now - u.since >= DAY_MS) Use(now).also { used[type] = it } else u
    }

    @Synchronized fun allows(type: Int, now: Long): Boolean = of(type, now).spent < limitMs

    /** Soma o tempo; true = acabou. */
    @Synchronized fun spend(type: Int, ms: Long, now: Long): Boolean {
        val u = of(type, now)
        u.spent += ms.coerceAtLeast(0)
        return u.spent >= limitMs
    }

    @Synchronized fun exhaust(type: Int, now: Long) { of(type, now).spent = limitMs }

    @Synchronized fun reset() = used.clear()

    private companion object { const val DAY_MS = 24L * 60 * 60 * 1000 }
}

/** As ações das notificações do AureaMCP (Aprovar/Recusar, Pausar, Parar). */
class McpActionReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val id = intent.getLongExtra(EXTRA_ID, 0)
        when (intent.action) {
            ACTION_APPROVE -> { McpAgentHub.answerConfirm(id, true); McpAgentService.clearConfirm(context, id) }
            ACTION_DENY -> { McpAgentHub.answerConfirm(id, false); McpAgentService.clearConfirm(context, id) }
            ACTION_PAUSE -> McpAgentHub.pauseFromNotification()
            ACTION_STOP -> McpAgentHub.stopFromNotification()
        }
    }

    companion object {
        const val EXTRA_ID = "id"
        const val ACTION_APPROVE = "com.aurea.aurea.mcp.APPROVE"
        const val ACTION_DENY = "com.aurea.aurea.mcp.DENY"
        const val ACTION_PAUSE = "com.aurea.aurea.mcp.PAUSE"
        const val ACTION_STOP = "com.aurea.aurea.mcp.STOP"
    }
}

/** Os ganchos do Android para o [McpAgentHub] (registrados no AureaApplication). */
class AndroidMcpPlatform(private val app: Application) : McpAgentHub.Platform {
    private val main = Handler(Looper.getMainLooper())
    override fun startService() { McpAgentService.start(app) }
    override fun stopService() { McpAgentService.stop(app) }
    override fun callStarted() = McpAgentService.callStarted(app)
    override fun callEnded() = McpAgentService.callEnded()
    override fun keepAwake(ms: Long) = McpAgentService.keepAwake(app, ms)
    override fun batteryRestricted(): Boolean =
        runCatching { !(app.getSystemService(Context.POWER_SERVICE) as PowerManager).isIgnoringBatteryOptimizations(app.packageName) }.getOrDefault(false)
    override fun openBatterySettings() {
        // A lista do sistema (a pessoa escolhe o Aurea): o pedido direto exige uma permissão que a Play restringe.
        val list = Intent(android.provider.Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS)
        val details = Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS, android.net.Uri.parse("package:" + app.packageName))
        for (i in listOf(list, details)) if (runCatching { app.startActivity(i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) }.isSuccess) return
    }
    override fun showConfirm(id: Long, tool: String, agent: String, detail: String) = McpAgentService.showConfirm(app, id, tool, agent, detail)
    override fun clearConfirm(id: Long) = McpAgentService.clearConfirm(app, id)
    override fun requestPushToken(onToken: (String?) -> Unit) = McpPushService.requestToken(app) { t -> main.post { onToken(t) } }
    override fun deletePushToken() = McpPushService.deleteToken()
    override fun notificationPermission(): String? = if (Build.VERSION.SDK_INT >= 33) "android.permission.POST_NOTIFICATIONS" else null
    override fun notificationsAllowed(): Boolean = McpAgentService.canNotify(app)
    /** Sem tela e sem serviço: o editor sai da memória (salva e desliga o motor, como fechar o app). */
    override fun serviceStopped() { main.post { (app as? AureaApplication)?.releaseEditorIfIdle() } }
}
