package com.aurea.aurea.config

import android.content.Context
import android.os.SystemClock
import android.provider.Settings
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import kotlinx.coroutines.delay

@ConsistentCopyVisibility
data class BetaMigrationConfig private constructor(val id: String, val graceSeconds: Int) {
    companion object {
        const val ID = "beta-1.0.0"
        const val GRACE_SECONDS = 600

        internal fun validated(id: String, graceSeconds: Any?): BetaMigrationConfig? =
            if (id == ID && (graceSeconds as? Number)?.toDouble() == GRACE_SECONDS.toDouble()) {
                BetaMigrationConfig(ID, GRACE_SECONDS)
            } else null
    }
}

internal enum class BetaMigrationPhase { Ready, Active, Expired }

internal data class BetaMigrationStatus(val phase: BetaMigrationPhase, val remainingMillis: Long = 0)

internal data class BetaMigrationClock(val wallMillis: Long, val elapsedMillis: Long, val bootCount: Int)

internal object BetaMigrationPolicy {
    fun isBridge(packageName: String, playStore: Boolean, optedIn: Boolean): Boolean =
        optedIn && !playStore && packageName == "com.aurea.aurea"

    fun status(
        config: BetaMigrationConfig?,
        start: BetaMigrationClock?,
        now: BetaMigrationClock,
        expired: Boolean,
    ): BetaMigrationStatus? {
        if (config == null) return null
        if (expired) return BetaMigrationStatus(BetaMigrationPhase.Expired)
        if (start == null) return BetaMigrationStatus(BetaMigrationPhase.Ready)
        val sameBoot = start.bootCount >= 0 && start.bootCount == now.bootCount
        val elapsed = if (sameBoot) now.elapsedMillis - start.elapsedMillis else now.wallMillis - start.wallMillis
        val duration = config.graceSeconds * 1000L
        return if (elapsed in 0 until duration) {
            BetaMigrationStatus(BetaMigrationPhase.Active, duration - elapsed)
        } else BetaMigrationStatus(BetaMigrationPhase.Expired)
    }
}

/** An installation gets one window. The same-boot clock survives process restarts. */
internal class BetaMigrationSession(context: Context) {
    private val preferences = context.getSharedPreferences(BetaMigrationConfig.ID, Context.MODE_PRIVATE)
    private val bootCount = runCatching {
        Settings.Global.getInt(context.contentResolver, Settings.Global.BOOT_COUNT, -1)
    }.getOrDefault(-1)

    var start by mutableStateOf(
        preferences.getLong("wall", 0).takeIf { it > 0 }?.let {
            BetaMigrationClock(it, preferences.getLong("elapsed", 0), preferences.getInt("boot", -1))
        },
    )
        private set

    var expired by mutableStateOf(preferences.getBoolean("expired", false))
        private set

    private fun now() = BetaMigrationClock(System.currentTimeMillis(), SystemClock.elapsedRealtime(), bootCount)

    fun status(config: BetaMigrationConfig?): BetaMigrationStatus? =
        BetaMigrationPolicy.status(config, start, now(), expired)

    fun begin(config: BetaMigrationConfig?): Boolean {
        if (config == null || start != null || expired) return false
        val time = now()
        val saved = preferences.edit().putLong("wall", time.wallMillis).putLong("elapsed", time.elapsedMillis)
            .putInt("boot", time.bootCount).commit()
        if (saved) start = time
        return saved
    }

    fun finish() {
        if (expired) return
        preferences.edit().putBoolean("expired", true).apply()
        expired = true
    }
}

@Composable
internal fun rememberBetaMigrationStatus(
    session: BetaMigrationSession?,
    config: BetaMigrationConfig?,
): BetaMigrationStatus? {
    if (session == null || config == null) return null
    val start = session.start
    val expired = session.expired
    val tick by produceState(0L, session, config, start, expired) {
        while (true) {
            val current = session.status(config) ?: break
            if (current.phase != BetaMigrationPhase.Active) break
            delay(minOf(current.remainingMillis, 1000L))
            value++
        }
    }
    return remember(session, config, start, expired, tick) { session.status(config) }
}
