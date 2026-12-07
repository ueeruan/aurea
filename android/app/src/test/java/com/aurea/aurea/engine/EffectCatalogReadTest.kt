package com.aurea.aurea.engine

import java.nio.ByteBuffer
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 1.1.5 (relatos dos testadores): plugins "instalados" que não apareciam no
 * navegador/busca e atalhos que viravam "Efeito indisponível". A leitura do
 * catálogo parava em 1024 linhas e 64 KiB de texto, e os plugins são as
 * ÚLTIMAS linhas (entram depois dos embutidos). Aqui um motor de mentira com
 * as mesmas regras de escrita do `Engine::query_effect_catalog`.
 */
class EffectCatalogReadTest {

    private class FakeCatalog(var names: List<String>) {
        var growOnQuery = 0
        var queries = 0

        fun size(): IntArray = intArrayOf(names.size, names.sumOf { it.toByteArray().size + CATEGORY.size })

        fun query(rows: ByteBuffer, capacity: Int, blob: ByteBuffer): Int {
            queries++
            if (growOnQuery > 0) {
                names = names + List(growOnQuery) { "Novo plugin $it" }
                growOnQuery = 0
            }
            var cursor = 0
            var written = 0
            for ((index, name) in names.withIndex()) {
                if (written >= capacity) break
                val b = written * EffectCatalogEntry.ROW_BYTES
                rows.putInt(b, index + 1)
                rows.putInt(b + 4, 0)
                rows.putInt(b + 8, 1)
                // put_string: sem espaço no blob, o texto sai vazio.
                fun put(bytes: ByteArray, at: Int) {
                    if (cursor + bytes.size > blob.capacity()) {
                        rows.putInt(at, 0); rows.putInt(at + 4, 0); return
                    }
                    for ((k, v) in bytes.withIndex()) blob.put(cursor + k, v)
                    rows.putInt(at, cursor); rows.putInt(at + 4, bytes.size)
                    cursor += bytes.size
                }
                put(name.toByteArray(), b + 12)
                put(CATEGORY, b + 20)
                rows.putInt(b + 28, 0)
                written++
            }
            return written
        }
    }

    private fun pluginNames(count: Int) = List(count) { i ->
        // Nomes longos: o texto passa de 64 KiB bem antes das 1100 linhas.
        "Plugin de teste numero $i com um nome comprido para encher o texto do catalogo"
    }

    @Test
    fun readsEveryRowBeyondTheOld1024RowAnd64KiBCaps() {
        val fake = FakeCatalog(pluginNames(1100))
        assertTrue(fake.size()[1] > 64 * 1024)
        val catalog = EffectCatalogEntry.readAll(fake::size, fake::query)
        assertEquals(1100, catalog.size)
        // O ÚLTIMO (o plugin recém-instalado) está lá, com o nome inteiro.
        assertEquals(fake.names.last(), catalog.last().name)
        assertEquals("Plugins", catalog.last().category)
        assertTrue(catalog.all { it.name.isNotEmpty() })
        assertEquals(1, fake.queries)
    }

    @Test
    fun rereadsWhenAPluginArrivesBetweenSizeAndQuery() {
        val fake = FakeCatalog(pluginNames(600)).apply { growOnQuery = 40 }
        val catalog = EffectCatalogEntry.readAll(fake::size, fake::query)
        assertEquals(640, catalog.size)
        assertEquals("Novo plugin 39", catalog.last().name)
        assertTrue(catalog.all { it.name.isNotEmpty() })
    }

    @Test
    fun emptyCatalogReadsAsEmpty() {
        val fake = FakeCatalog(emptyList())
        assertEquals(0, EffectCatalogEntry.readAll(fake::size, fake::query).size)
    }

    private companion object {
        val CATEGORY = "Plugins".toByteArray()
    }
}
