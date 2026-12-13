package com.aurea.aurea.state

import java.io.File

/**
 * 1.2.0 (F7): um material de um pacote PBR em ZIP, como o motor reconheceu
 * (`scene3d::import_pbr_archive`, PbrArchive.hpp). [maps] segue a ordem do motor:
 * albedo, normal, roughness, metallic, ao, height, emissive, opacity, orm ("" = não veio).
 * As seis primeiras são a mesma ordem dos mapas da forma 3D e do terreno.
 * Par do iOS: `PbrArchiveMaterial` (Shape3DViews.swift).
 */
data class PbrArchiveMaterial(
    val name: String,
    val normalDirectX: Boolean,
    val maps: List<String>,
    val unknown: List<String>,
) {
    /** Índices dos mapas que vieram (só os 6 que a forma e o terreno usam). */
    val recognized: List<Int> get() = (0 until SHAPE_MAPS).filter { maps.getOrNull(it).orEmpty().isNotEmpty() }

    companion object {
        const val MAP_COUNT = 9
        const val SHAPE_MAPS = 6

        /** A resposta plana da ponte: [código, n, por material: nome, dx, 9 mapas, k, k caminhos]. */
        fun parse(r: Array<String>): Pair<Int, List<PbrArchiveMaterial>> {
            val code = r.getOrNull(0)?.toIntOrNull() ?: 10
            val count = r.getOrNull(1)?.toIntOrNull() ?: 0
            val out = ArrayList<PbrArchiveMaterial>()
            var i = 2
            repeat(count) {
                if (i + 2 + MAP_COUNT > r.size) return code to out
                val name = r[i]
                val dx = r[i + 1] == "1"
                val maps = r.copyOfRange(i + 2, i + 2 + MAP_COUNT).toList()
                i += 2 + MAP_COUNT
                val k = r.getOrNull(i)?.toIntOrNull()?.coerceIn(0, r.size) ?: 0
                i += 1
                val unknown = r.copyOfRange(i.coerceAtMost(r.size), (i + k).coerceAtMost(r.size)).toList()
                i += k
                out += PbrArchiveMaterial(name, dx, maps, unknown)
            }
            return code to out
        }

        /**
         * Copia o ZIP escolhido para o cache e pede ao motor para extrair e reconhecer
         * (pasta nova em `projetos/materiais/`). Bloqueia: chamar fora da thread principal.
         */
        fun import(context: android.content.Context, engine: com.aurea.aurea.engine.AureaEngine, uri: android.net.Uri): Pair<Int, List<PbrArchiveMaterial>> {
            val zip = File(context.cacheDir, "material-${java.util.UUID.randomUUID()}.zip")
            return try {
                val copied = context.contentResolver.openInputStream(uri)?.use { i -> zip.outputStream().use { i.copyTo(it) }; true } ?: false
                if (!copied) return 10 to emptyList()
                parse(engine.importPbrArchive(zip.absolutePath, newDirectory(File(context.filesDir, "projetos")).absolutePath))
            } catch (_: Exception) {
                10 to emptyList()
            } finally {
                zip.delete()
            }
        }

        /** Pasta nova para extrair um pacote (`projetos/materiais/<id>`): viaja com os projetos. */
        fun newDirectory(projects: File): File =
            File(File(projects, "materiais").apply { mkdirs() }, java.util.UUID.randomUUID().toString())
    }
}
