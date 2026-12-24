package com.aurea.aurea.mcp

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** O serviço do AureaMCP sai antes das 6 h por dia que o Android 15+ dá a cada tipo. */
class AgentTimeBudgetTest {
    private val hour = 60L * 60 * 1000

    @Test fun acabaAntesDoLimiteDoSistema() {
        val b = AgentTimeBudget()
        assertFalse(b.spend(1, 5 * hour, 5 * hour))
        assertTrue(b.allows(1, 5 * hour))
        assertTrue(b.spend(1, hour * 3 / 4, 6 * hour))
        assertFalse(b.allows(1, 6 * hour))
    }

    @Test fun cadaTipoTemOSeu() {
        val b = AgentTimeBudget()
        b.exhaust(1, 0)
        assertFalse(b.allows(1, hour))
        assertTrue(b.allows(2, hour))
    }

    @Test fun voltaComOAppNaTelaOuNoDiaSeguinte() {
        val b = AgentTimeBudget()
        b.exhaust(1, 0)
        assertFalse(b.allows(1, 23 * hour))
        assertTrue(b.allows(1, 24 * hour))
        b.exhaust(1, 24 * hour)
        b.reset()
        assertTrue(b.allows(1, 25 * hour))
    }
}
