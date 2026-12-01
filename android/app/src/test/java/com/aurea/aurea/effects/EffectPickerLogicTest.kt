package com.aurea.aurea.effects

import com.aurea.aurea.editor.panels.effectTypeId
import com.aurea.aurea.engine.EffectCatalogEntry
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * A lógica do escolhedor de efeitos (aba "Adicionar"): abas, áudio, categorias,
 * recentes, favoritos e a busca sem acento/caixa em vários idiomas.
 */
class EffectPickerLogicTest {

    private fun fx(key: String, name: String, category: String) =
        EffectCatalogEntry(typeId = effectTypeId(key), effectClass = 0, paramCount = 1, name = name, category = category)

    private val gaussian = fx("aurea.blur.gaussian", "Desfoque gaussiano", "Desfoque")
    private val lens = fx("aurea.blur.lens", "Lente", "Desfoque")
    private val glow = fx("aurea.light.glow", "Brilho", "Luz")
    private val vhs = fx("aurea.glitch.vhs", "VHS", "Glitch")
    private val reverb = fx("aurea.audio.reverb", "Reverb", "Áudio")
    private val toneByKey = fx("aurea.audio.tone", "Gerador", "Áudio")
    private val toneByName = fx("aurea.audio.qualquer", "Tom", "Áudio")
    private val catalog = listOf(gaussian, lens, glow, vhs, reverb, toneByKey, toneByName)
    private val rasterFlags = listOf(1, 2, 4, 5, 12).fold(0) { mask, kind -> mask or (1 shl (8 + kind)) }

    @Test
    fun categoryIdsAreStableSlugsWithoutAccents() {
        assertEquals("controles_de_expressao", effectCategoryId("Controles de expressão"))
        assertEquals("audio", effectCategoryId("Áudio"))
        assertEquals("glitch", effectCategoryId("Glitch"))
        assertEquals("transicao", effectCategoryId("Transição"))
        assertTrue(effectCategoryId("???").isNotEmpty())
    }

    @Test
    fun cardIdIsTheUnsignedTypeId() {
        assertEquals("4294967295", effectCardId(-1))
        assertEquals("7", effectCardId(7))
    }

    @Test
    fun audioEffectsOnlyForLayersWithSoundButToneAlwaysShows() {
        val silent = pickableEffects(catalog, layerHasAudio = false)
        assertFalse(reverb in silent)
        assertTrue("o Tom gera som: serve até para camada muda", toneByKey in silent)
        assertTrue(toneByName in silent)
        assertTrue(gaussian in silent && glow in silent)
        assertEquals(catalog, pickableEffects(catalog, layerHasAudio = true))
        assertTrue(isAudioCategory("Áudio") && isAudioCategory("audio") && !isAudioCategory("Desfoque"))
    }

    @Test
    fun browsingFiltersByCategoryInCatalogOrder() {
        assertEquals(catalog, browseEffects(catalog, null))
        assertEquals(listOf(gaussian, lens), browseEffects(catalog, "Desfoque"))
        assertTrue(browseEffects(catalog, "Inexistente").isEmpty())
    }

    @Test
    fun rasterExtrusionUsesThe3dGroupAndOnlyOffersRasterLayers() {
        val extrusion = fx("aurea.generate.raster_extrude", "Extrusão 3D", "Gerar").copy(flags = rasterFlags)
        assertEquals(EffectGroup.ThreeD, effectGroupOf(extrusion))
        val choices = listOf(glow, extrusion)
        for (kind in listOf(1, 2, 4, 5, 12)) {
            assertEquals(choices, pickableEffects(choices, layerHasAudio = false, layerKind = kind))
        }
        for (kind in listOf(0, 3, 7, 8, 9, 10, 11)) {
            assertEquals(listOf(glow), pickableEffects(choices, layerHasAudio = true, layerKind = kind))
        }
        assertTrue(pickableEffects(choices, layerHasAudio = false, layerKind = 6).isEmpty())
    }

    @Test
    fun modelOnlyEffectsHonorTheNativeCatalogFlags() {
        val modelMask = 1 shl (8 + 10)
        val part = fx("aurea.3d.part_transform", "Animar parte 3D", "3D").copy(flags = modelMask)
        val text = fx("aurea.text3d.layout", "Text 3D Layout", "3D").copy(flags = modelMask or 2)
        val shape = fx("aurea.shape3d.layout", "Shape 3D Layout", "3D").copy(flags = modelMask or 4)
        val choices = listOf(glow, part, text, shape)
        assertEquals(listOf(glow), pickableEffects(choices, false, 5))
        assertEquals(listOf(glow, part), pickableEffects(choices, false, 10, false, false))
        assertEquals(listOf(glow, part, text), pickableEffects(choices, false, 10, true, false))
        assertEquals(listOf(glow, part, shape), pickableEffects(choices, false, 10, false, true))
    }

    @Test
    fun recentsKeepUseOrderAndDropWhatIsNotOffered() {
        val recents = listOf(glow.typeId, 12345, gaussian.typeId, glow.typeId, reverb.typeId)
        val silent = pickableEffects(catalog, layerHasAudio = false)
        assertEquals(listOf(glow, gaussian), recentEffects(recents, silent))
    }

    @Test
    fun favoritesFollowCatalogOrder() {
        val favorites = setOf(vhs.typeId, gaussian.typeId)
        assertEquals(listOf(gaussian, vhs), favoriteEffects(favorites, catalog))
        assertTrue(favoriteEffects(emptySet(), catalog).isEmpty())
    }

    @Test
    fun pushRecentMovesToFrontWithoutDuplicatesAndCaps() {
        assertEquals(listOf(3, 1, 2), pushRecent(listOf(1, 2, 3), 3, 12))
        assertEquals(listOf(9, 1, 2), pushRecent(listOf(1, 2, 3), 9, 3))
        assertEquals(listOf(5), pushRecent(emptyList(), 5, 12))
    }

    @Test
    fun toggleFavoriteAddsAndRemoves() {
        val on = toggleFavorite(emptySet(), 4)
        assertEquals(setOf(4), on)
        assertEquals(emptySet<Int>(), toggleFavorite(on, 4))
    }

    @Test
    fun recentsSurviveTheRoundTripAndIgnoreGarbage() {
        val list = listOf(-5, 12, 700)
        assertEquals(list, parseRecents(formatRecents(list)))
        assertEquals(listOf(1, 2), parseRecents("1,,x, 2,1"))
        assertTrue(parseRecents(null).isEmpty())
        assertTrue(parseRecents("").isEmpty())
    }

    private val docs = mapOf(
        // Nome em inglês (exibido) + nomes traduzidos; o resto é categoria/descrição/sinônimo.
        gaussian.typeId to effectSearchDoc(listOf("Gaussian Blur", "Desfoque gaussiano", "Размытие по Гауссу"), listOf("Desfoque", categorySynonyms("Desfoque"))),
        lens.typeId to effectSearchDoc(listOf("Lens", "Lente"), listOf("Desfoque", "simula a lente da câmera", categorySynonyms("Desfoque"))),
        glow.typeId to effectSearchDoc(listOf("Glow", "Brilho"), listOf("Luz", "um halo de luz em volta do que é claro", categorySynonyms("Luz"))),
        vhs.typeId to effectSearchDoc(listOf("VHS"), listOf("Glitch", "fita analógica gasta, com desfoque de cor", categorySynonyms("Glitch"))),
    )
    private val searchable = listOf(gaussian, lens, glow, vhs)

    @Test
    fun searchIgnoresAccentsAndCase() {
        assertEquals(gaussian, searchEffects(searchable, docs, "GAUSSIANO").first())
        assertEquals(gaussian, searchEffects(searchable, docs, "desfoque gaussiano").first())
        assertEquals(listOf(vhs), searchEffects(searchable, docs, "analogica"))
    }

    @Test
    fun searchFindsNamesInOtherLanguagesAndCategorySynonyms() {
        assertEquals(listOf(gaussian), searchEffects(searchable, docs, "размытие по"))
        // "blur" é sinônimo da categoria Desfoque: a Lente não tem "blur" em nome nenhum.
        val blur = searchEffects(searchable, docs, "blur")
        assertTrue(gaussian in blur && lens in blur)
        assertFalse(glow in blur)
        // Achado no nome vem antes do achado só no sinônimo, qualquer que seja a ordem do catálogo.
        assertEquals(listOf(gaussian, lens), searchEffects(listOf(lens, gaussian), docs, "blur"))
    }

    @Test
    fun searchPutsNameHitsBeforeDescriptionHits() {
        // "desfoque" está no NOME pt do Gaussiano, e só na descrição/categoria dos outros.
        val r = searchEffects(searchable, docs, "desfoque")
        assertEquals(gaussian, r.first())
        assertTrue(vhs in r && lens in r)
        assertTrue(r.indexOf(gaussian) < r.indexOf(vhs))
    }

    @Test
    fun searchRanksPrefixThenWordThenInsideThenElsewhere() {
        val inside = fx("t.inside", "Excelente", "Cor")
        val prefix = fx("t.prefix", "Lente", "Cor")
        val elsewhere = fx("t.elsewhere", "Azul", "Cor")
        val word = fx("t.word", "Olho de lente", "Cor")
        val exact = fx("t.exact", "Len", "Cor")
        val d = mapOf(
            inside.typeId to effectSearchDoc(listOf("Excelente"), emptyList()),
            prefix.typeId to effectSearchDoc(listOf("Lente"), emptyList()),
            elsewhere.typeId to effectSearchDoc(listOf("Azul"), listOf("um lenço azul")),
            word.typeId to effectSearchDoc(listOf("Olho de lente"), emptyList()),
            exact.typeId to effectSearchDoc(listOf("Len"), emptyList()),
        )
        assertEquals(
            listOf(exact, prefix, word, inside, elsewhere),
            searchEffects(listOf(elsewhere, inside, word, prefix, exact), d, "LEN"),
        )
    }

    @Test
    fun nameHitsBeatTagAndDescriptionPoints() {
        // AE 2026: "warp" achava primeiro quem tinha a ETIQUETA "warp" (etiqueta ×7)
        // e só depois "Warp (Styles)". Nome igual/começando com o texto vem antes.
        val styles = fx("t.styles", "Deformar (estilos)", "Distorcer")
        val tagged = fx("t.tagged", "Ondular", "Distorcer")
        val d = mapOf(
            styles.typeId to effectSearchDoc(listOf("Deformar (estilos)", "Warp (Styles)"), emptyList()),
            tagged.typeId to effectSearchDoc(listOf("Ondular", "Wave"), listOf("warp")),
        )
        val fields = mapOf(
            styles.typeId to EffectScoreFields(emptyList(), "Deformar (estilos)", "Warp (Styles)", ""),
            tagged.typeId to EffectScoreFields(listOf("warp"), "Ondular", "Wave", "warp"),
        )
        assertEquals(listOf(styles, tagged), searchEffects(listOf(tagged, styles), d, "warp", fields))
        assertEquals(listOf(styles, tagged), searchEffects(listOf(tagged, styles), d, "WARP", fields))
    }

    @Test
    fun everyTermMustMatchAndBlankFindsNothing() {
        assertTrue(searchEffects(searchable, docs, "vhs brilho").isEmpty())
        assertTrue(searchEffects(searchable, docs, "   ").isEmpty())
        assertEquals(listOf(glow), searchEffects(searchable, docs, "  halo   claro "))
    }

    @Test
    fun categorySynonymsCoverKnownCategoriesOnly() {
        assertTrue(categorySynonyms("Desfoque").contains("blur"))
        assertTrue(categorySynonyms("Áudio").contains("sound"))
        assertEquals("", categorySynonyms("Categoria que o motor inventou"))
    }

    // --- Tela "Adicionar efeito": grupos, destaques e ferramentas-efeito ---------

    @Test
    fun groupsJoinPortugueseAndEnglishEngineCategories() {
        assertEquals(EffectGroup.ColorLight, effectGroupOf(fx("a", "x", "Cor")))
        assertEquals(EffectGroup.ColorLight, effectGroupOf(fx("b", "x", "Color")))
        assertEquals(EffectGroup.ColorLight, effectGroupOf(glow))
        assertEquals(EffectGroup.Distort, effectGroupOf(fx("c", "x", "Distort")))
        assertEquals(EffectGroup.Matte, effectGroupOf(fx("d", "x", "Keying")))
        assertEquals(EffectGroup.Text, effectGroupOf(fx("e", "x", "Text")))
        assertEquals(EffectGroup.Audio, effectGroupOf(reverb))
        assertEquals(EffectGroup.Other, effectGroupOf(fx("f", "x", "Categoria que o motor inventou")))
    }

    @Test
    fun whatTheEffectDoesBeatsItsEngineCategory() {
        assertEquals(EffectGroup.DrawEdge, effectGroupOf(fx("aurea.stylize.stroke_outline", "Contorno", "Estilizar")))
        assertEquals(EffectGroup.Motion, effectGroupOf(fx("aurea.motion.wiggle", "Agitar", "Distorcer")))
        assertEquals(EffectGroup.Stylize, effectGroupOf(fx("aurea.stylize.halftone", "Meio-tom", "Estilizar")))
    }

    @Test
    fun groupEntriesKeepFixedGroupOrderAndSkipEmptyGroups() {
        val groups = groupEntries(listOf(vhs, gaussian, glow, lens))
        assertEquals(listOf(EffectGroup.ColorLight, EffectGroup.Blur, EffectGroup.Glitch), groups.map { it.first })
        assertEquals(listOf(gaussian, lens), groups.first { it.first == EffectGroup.Blur }.second)
    }

    @Test
    fun toolsLiveInTheirGroupsAndAreRecognisedByTypeId() {
        val captions = toolCatalogEntry(EffectTool.Captions, "Legendas automáticas")
        val camera = toolCatalogEntry(EffectTool.CameraTrack, "Rastreio de câmera")
        val mask = toolCatalogEntry(EffectTool.Mask, "Máscara")
        assertEquals(EffectGroup.Text, effectGroupOf(captions))
        assertEquals(EffectGroup.Motion, effectGroupOf(camera))
        assertEquals(EffectGroup.Matte, effectGroupOf(mask))
        assertEquals(EffectTool.Mask, effectToolOf(mask.typeId))
        assertEquals(null, effectToolOf(gaussian.typeId))
        // Rastreio de câmera só para vídeo (tipo 1).
        assertTrue(EffectTool.CameraTrack in pickableTools(1))
        assertFalse(EffectTool.CameraTrack in pickableTools(4))
        assertFalse(EffectTool.Captions in pickableTools(4))
        assertTrue(EffectTool.Mask in pickableTools(4))
    }

    @Test
    fun bannerPrefersTheChosenEffectAndNeverATool() {
        val captions = toolCatalogEntry(EffectTool.Captions, "Legendas")
        val title = fx("aurea.text.animator", "Animador", "Text")
        assertEquals(title, groupBannerEntry(EffectGroup.Text, listOf(captions, title)))
        assertEquals(null, groupBannerEntry(EffectGroup.Text, listOf(captions)))
        val radial = fx("aurea.blur.radial_blur_reference", "Radial", "Desfoque")
        assertEquals(radial, groupBannerEntry(EffectGroup.Blur, listOf(gaussian, radial)))
    }

    @Test
    fun featuredFollowsTheCuratedOrderAndOnlyWhatExists() {
        val deep = fx("aurea.light.deep_glow", "Deep Glow", "Luz")
        val captions = toolCatalogEntry(EffectTool.Captions, "Legendas")
        assertEquals(listOf(deep, vhs, captions), featuredEntries(listOf(gaussian, vhs, deep, captions)))
    }

    @Test
    fun featuredAppendsNewEffectsOnceAfterTheCuratedOnes() {
        val chroma = fx("aurea.key.chroma", "Chroma key", "Recorte")
        val fresh = EffectCatalogEntry(typeId = effectTypeId("aurea.stylize.novo"), effectClass = 0, paramCount = 0,
            name = "Novo", category = "Estilizar", flags = 1)
        assertEquals(listOf(chroma, fresh), featuredEntries(listOf(fresh, gaussian, chroma)))
    }

    @Test
    fun newGroupsTakeRepeatAndVisibilityEffects() {
        assertEquals(EffectGroup.Repeat, effectGroupOf(fx("aurea.stylize.motion_tile", "Motion Tile", "Estilizar")))
        assertEquals(EffectGroup.Visibility, effectGroupOf(fx("aurea.transition.linear_wipe", "Limpar linear", "Transição")))
        assertEquals(EffectGroup.DrawEdge, effectGroupOf(fx("aurea.draw.drawing_progress", "Progresso do desenho", "Desenho")))
        assertEquals(EffectGroup.Time, effectGroupOf(fx("aurea.time.echo", "Eco", "Tempo")))
    }

    @Test
    fun adjacentGroupsStopAtTheEnds() {
        val order = listOf(EffectGroup.ColorLight, EffectGroup.Blur, EffectGroup.Glitch)
        assertEquals(null to EffectGroup.Blur, adjacentGroups(order, EffectGroup.ColorLight))
        assertEquals(EffectGroup.ColorLight to EffectGroup.Glitch, adjacentGroups(order, EffectGroup.Blur))
        assertEquals(null to null, adjacentGroups(order, EffectGroup.Audio))
    }

    @Test
    fun groupRowKeysNeverCollideWithTheFixedHomeKeys() {
        // Regressão 0.3.0: com um plugin instalado, a linha que começava no grupo
        // "plugins" usava a chave "plugins", a mesma da porta, e o app fechava.
        val fixed = setOf(HOME_RECOMMENDED_KEY, HOME_QUICK_KEY, HOME_CATEGORIES_HEADER_KEY, EMPTY_ITEM_KEY, "plugins")
        val rows = EffectGroup.entries.chunked(2) + EffectGroup.entries.chunked(1) +
            EffectGroup.entries.drop(1).chunked(2)
        val keys = rows.map(::groupRowKey)
        keys.forEach { assertFalse("chave $it colide com uma chave fixa", it in fixed) }
        // Cada arranjo de linhas tem chaves únicas entre si.
        listOf(EffectGroup.entries.chunked(2), EffectGroup.entries.drop(1).chunked(2)).forEach { layout ->
            val k = layout.map(::groupRowKey)
            assertEquals(k.size, k.toSet().size)
        }
    }

    /** Bugs 0.3.4 (bug 3): monta a tela inicial e as grades com 1 e com 2 plugins instalados. */
    @Test
    fun browserListKeysAreUniqueWithOneAndTwoPlugins() {
        val pluginA = fx("plugin.aurea_test.a", "Plugin A", "Plugins")
        val pluginB = fx("plugin.aurea_test.b", "Plugin B", "Plugins")
        val captions = toolCatalogEntry(EffectTool.Captions, "Legendas")
        listOf(listOf(pluginA), listOf(pluginA, pluginB)).forEach { plugins ->
            // O catálogo pode chegar com uma entrada repetida (mesmo typeId): fica uma.
            val sorted = distinctEffects(catalog + captions + plugins + plugins.first())
            assertEquals(sorted.size, sorted.map { it.typeId }.toSet().size)
            val groups = groupEntries(sorted)
            assertTrue(groups.any { it.first == EffectGroup.Plugins && it.second.size == plugins.size })
            for (recommended in listOf(true, false)) for (quick in listOf(true, false)) {
                val rows = browserHomeRows(recommended, quick, groups.map { it.first })
                val keys = rows.map { it.key }
                assertEquals("chave repetida na tela inicial: $keys", keys.size, keys.toSet().size)
                assertTrue(keys.none { it == "plugins" })
                // Toda chave tem prefixo de tipo.
                assertTrue(keys.all { it.substringBefore(':') in setOf("section", "header", "category", "action") })
                // Todo grupo aparece numa linha, uma vez.
                val shown = rows.filterIsInstance<BrowserHomeRow.Categories>().flatMap { it.groups }
                assertEquals(groups.map { it.first }.filter { it != EffectGroup.Plugins }, shown)
            }
            // A grade de cada categoria (com a linha "vazio") e a busca: chaves únicas.
            groups.forEach { (_, entries) ->
                val keys = listOf(EMPTY_ITEM_KEY) + entries.map { effectItemKey(it.typeId) }
                assertEquals(keys.size, keys.toSet().size)
            }
            val pluginKeys = plugins.map { pluginItemKey("aurea_test." + it.name) }
            assertEquals(pluginKeys.size, pluginKeys.toSet().size)
        }
        // As famílias de chave não se cruzam, mesmo com um plugin chamado "plugins".
        val mixed = listOf(groupRowKey(listOf(EffectGroup.Plugins)), pluginItemKey("plugins"),
            tagItemKey("plugins"), effectItemKey(effectTypeId("plugins")), EMPTY_ITEM_KEY)
        assertEquals(mixed.size, mixed.toSet().size)
        // Grupo repetido por engano não repete a linha.
        val dup = browserHomeRows(false, false, listOf(EffectGroup.Plugins, EffectGroup.Plugins)).map { it.key }
        assertEquals(dup.size, dup.toSet().size)
    }

    @Test
    fun effectOnlyCropTakesTheRightHalfAndFillsTheTile() {
        // Prévia 320×200: metade "depois" começa em 161; quadrado = 159×159 centrado.
        val square = effectOnlyCrop(320, 200, 1f)
        assertEquals(listOf(161, 20, 159, 159), square.toList())
        // Ladrilho largo: usa a largura toda da metade e corta em altura.
        val wide = effectOnlyCrop(320, 200, 2f)
        assertEquals(161, wide[0]); assertEquals(159, wide[2]); assertTrue(wide[3] < 200)
    }

    // --- Omega efeitos (navegador, P0-6) ------------------------------------------

    @Test
    fun groupOrderIsTheReferenceThenAureaExtrasThenOther() {
        assertEquals(
            // Funções do AUREA (13/11/2026): "Funções do Aurea" é o primeiro ladrilho.
            listOf(
                "aurea_tools",
                "color_light", "halos_reflections", "draw_edge", "blur", "distort", "procedural", "3d",
                "motion", "repeat", "matte", "visibility", "text", "stylize", "video_film",
                "glitch", "time", "audio", "utility", "plugins", "other",
            ),
            EffectGroup.entries.map { it.id },
        )
        val captions = toolCatalogEntry(EffectTool.Captions, "Legendas")
        val groups = groupEntries(listOf(vhs, captions, glow)).map { it.first }
        assertEquals(listOf(EffectGroup.ColorLight, EffectGroup.Text, EffectGroup.Glitch), groups)
    }

    @Test
    fun revisedEffectsAppearInTheirDedicatedGroups() {
        val aura = fx("aurea.light.spectral_aura", "Aura espectral", "Luz")
        val tape = fx("aurea.stylize.analog_tape_damage", "Degradação de fita VHS", "Glitch")
        val repeat = fx("aurea.distort.repeated_transform", "Transformações múltiplas", "Distorcer")
        assertEquals(
            listOf(
                EffectGroup.ColorLight to listOf(glow),
                EffectGroup.HalosReflections to listOf(aura),
                EffectGroup.Repeat to listOf(repeat),
                EffectGroup.VideoFilm to listOf(tape),
                EffectGroup.Glitch to listOf(vhs),
            ),
            groupEntries(listOf(tape, repeat, vhs, aura, glow)),
        )
    }

    @Test
    fun recommendedStartFromTheCurationSkipAppliedAndFillWithNewOnes() {
        val deep = fx("aurea.light.deep_glow", "Deep Glow", "Luz")
        val chroma = fx("aurea.key.chroma", "Chroma key", "Recorte")
        val captions = toolCatalogEntry(EffectTool.Captions, "Legendas")
        val fresh = EffectCatalogEntry(typeId = effectTypeId("aurea.stylize.novo"), effectClass = 0, paramCount = 0,
            name = "Novo", category = "Estilizar", flags = 1)
        val all = listOf(gaussian, vhs, deep, fresh, chroma, captions)
        // Curadoria na ordem dela (chroma, deep, vhs, legendas), sem o VHS que a camada já tem, e o novo no fim.
        assertEquals(listOf(chroma, deep, captions, fresh), recommendedEffects(all, layerKind = 4, applied = listOf(vhs.typeId)))
        assertEquals(listOf(chroma, deep), recommendedEffects(all, layerKind = 4, applied = listOf(vhs.typeId), max = 2))
        assertEquals(6, recommendedEffects(all + (1..9).map {
            EffectCatalogEntry(typeId = effectTypeId("t.novo.$it"), effectClass = 0, paramCount = 0, name = "N$it", category = "Cor", flags = 1)
        }, layerKind = 4, applied = emptyList()).size)
    }

    @Test
    fun recommendedFollowTheLayer() {
        val newAudio = EffectCatalogEntry(typeId = effectTypeId("aurea.audio.novo"), effectClass = 0, paramCount = 0,
            name = "Eco novo", category = "Áudio", flags = 1)
        val extrusion = EffectCatalogEntry(typeId = effectTypeId("aurea.generate.raster_extrude"), effectClass = 0, paramCount = 0,
            name = "Extrusão", category = "Gerar", flags = rasterFlags or 1)
        val all = listOf(vhs, newAudio, extrusion)
        assertEquals(listOf(vhs), recommendedEffects(all, layerKind = 3, applied = emptyList(), layerHasAudio = false))
        assertEquals(listOf(vhs, newAudio, extrusion), recommendedEffects(all, layerKind = 1, applied = emptyList(), layerHasAudio = true))
    }

    @Test
    fun favoritesPageAndGridColumnsFollowTheScreenWidth() {
        assertEquals(8, favoritesPerPage(360f))
        assertEquals(10, favoritesPerPage(411f))
        assertEquals(2, favoritesPerPage(10f))
        assertEquals(3, categoryGridColumns(360f))
        assertEquals(3, categoryGridColumns(411f))
        assertEquals(5, categoryGridColumns(600f))
        assertEquals(1, categoryGridColumns(100f))
    }

    @Test
    fun quickPagesPutRecentsFirstThenFavoritesInPages() {
        val pages = quickPages(listOf(1, 2), (10..19).toList(), perPage = 8)
        assertEquals(listOf(true, false, false), pages.map { it.first })
        assertEquals(listOf(1, 2), pages[0].second)
        assertEquals((10..17).toList(), pages[1].second)
        assertEquals(listOf(18, 19), pages[2].second)
        assertTrue(quickPages(emptyList<Int>(), emptyList(), 8).isEmpty())
        assertEquals(listOf(false), quickPages(emptyList(), listOf(1), 8).map { it.first })
        // Recentes: no máximo 8 (e nunca mais do que cabe numa página).
        assertEquals(8, quickPages((1..12).toList(), emptyList(), 10)[0].second.size)
        assertEquals(6, quickPages((1..12).toList(), emptyList(), 6)[0].second.size)
        // A página enche por coluna, como a referência.
        assertEquals(listOf(0 to 0, 0 to 1, 1 to 0, 1 to 1), (0..3).map(::quickCell))
    }

    @Test
    fun presetCodesAreTwoDigits() {
        assertEquals("01", presetCode(0))
        assertEquals("10", presetCode(9))
        assertEquals("", presetCode(-1))
    }

    @Test
    fun effectRefsReadOldIntegersUnsignedIdsAndVariations() {
        assertEquals(EffectRef(12), parseEffectRef("12"))
        assertEquals(EffectRef(-5), parseEffectRef("-5"))
        assertEquals(EffectRef(-5), parseEffectRef("4294967291"))
        assertEquals(EffectRef(12, 3), parseEffectRef(" 12/3 "))
        assertEquals(null, parseEffectRef("12/x"))
        assertEquals(null, parseEffectRef("12/-1"))
        assertEquals(null, parseEffectRef("x"))
        assertEquals(null, parseEffectRef(""))
        assertEquals(null, parseEffectRef("4294967296"))
        // A chave gravada usa o typeId sem sinal (igual ao iOS e ao id do cartão).
        assertEquals("4294967291", EffectRef(-5).key)
        assertEquals("4294967291/2", EffectRef(-5, 2).key)
        assertEquals(effectCardId(-5), EffectRef(-5).key)
    }

    @Test
    fun oldPreferencesMigrateAndNewOnesRoundTrip() {
        // Recentes antigos ("12,-5,7"): viram o efeito base, na mesma ordem.
        assertEquals(listOf(EffectRef(12), EffectRef(-5), EffectRef(7)), parseEffectRefs("12,-5,7"))
        assertEquals(listOf(EffectRef(12), EffectRef(-5, 1)), parseEffectRefs("12,-5/1,,x,12"))
        assertTrue(parseEffectRefs(null).isEmpty())
        val list = listOf(EffectRef(-5, 2), EffectRef(700), EffectRef(3, 0))
        assertEquals(list, parseEffectRefs(formatEffectRefs(list)))
        // Favoritos antigos (conjunto de inteiros com sinal) + os novos.
        assertEquals(setOf(EffectRef(7), EffectRef(7, 2), EffectRef(-9)), parseEffectRefSet(listOf("7", "7/2", "-9", "lixo")))
    }

    @Test
    fun recentAndFavoriteRefsMoveAndToggle() {
        val a = EffectRef(1); val b = EffectRef(1, 0); val c = EffectRef(2)
        assertEquals(listOf(b, a), pushRecentRef(listOf(a, b), b, 8))
        assertEquals(listOf(c, a), pushRecentRef(listOf(a, b), c, 2))
        val on = toggleFavoriteRef(setOf(a), b)
        assertEquals(setOf(a, b), on)
        assertEquals(setOf(b), toggleFavoriteRef(on, a))
    }

    @Test
    fun quickItemsDropWhatTheLayerDoesNotOfferAndVanishedVariations() {
        val presets: (Int) -> Int = { if (it == gaussian.typeId) 2 else 0 }
        val silent = pickableEffects(catalog, layerHasAudio = false)
        val recents = listOf(EffectRef(glow.typeId), EffectRef(12345), EffectRef(gaussian.typeId, 1), EffectRef(gaussian.typeId, 5), EffectRef(reverb.typeId))
        assertEquals(listOf(QuickItem(glow), QuickItem(gaussian, 1)), recentItems(recents, silent, presets))
        val favorites = setOf(EffectRef(vhs.typeId), EffectRef(gaussian.typeId, 1), EffectRef(gaussian.typeId), EffectRef(gaussian.typeId, 0), EffectRef(lens.typeId, 3))
        // Ordem do catálogo; dentro do efeito, a base e depois as variações.
        assertEquals(
            listOf(QuickItem(gaussian), QuickItem(gaussian, 0), QuickItem(gaussian, 1), QuickItem(vhs)),
            favoriteItems(favorites, catalog, presets),
        )
    }

    @Test
    fun referenceScoreWeighsTagNameEnglishAndDescription() {
        assertEquals(3, searchMatch("len", "len"))
        assertEquals(2, searchMatch("lente", "len"))
        assertEquals(1, searchMatch("olho de lente", "len"))
        assertEquals(0, searchMatch("azul", "len"))
        val f = EffectScoreFields(listOf("Glitch", "Retrô"), "VHS", "VHS", "Fita analógica gasta")
        assertEquals(21, effectSearchScore(f, "glitch"))
        assertEquals(21, effectSearchScore(f, "RETRÔ"))
        assertEquals(14, effectSearchScore(f, "retr"))
        assertEquals(15, effectSearchScore(f, "vhs"))
        assertEquals(1, effectSearchScore(f, "analog"))
        assertEquals(0, effectSearchScore(null, "vhs"))
    }

    @Test
    fun searchAddsTheReferenceScoreToTheAureaRank() {
        val signal = fx("aurea.glitch.signal", "Signal", "Glitch")
        val d = mapOf(
            vhs.typeId to effectSearchDoc(listOf("VHS"), listOf("Glitch")),
            signal.typeId to effectSearchDoc(listOf("Signal"), listOf("Glitch")),
        )
        // Os dois só têm "glitch" na categoria: sem pontos, vale a ordem do catálogo.
        assertEquals(listOf(signal, vhs), searchEffects(listOf(signal, vhs), d, "glitch"))
        // Com a etiqueta "glitch" só no VHS, ele sobe.
        val fields = mapOf(
            vhs.typeId to EffectScoreFields(listOf("glitch"), "VHS", "VHS", ""),
            signal.typeId to EffectScoreFields(emptyList(), "Signal", "Signal", ""),
        )
        assertEquals(listOf(vhs, signal), searchEffects(listOf(signal, vhs), d, "glitch", fields))
    }

    @Test
    fun tagChipsFilterAndMatchingTagsFollowWhatIsTyped() {
        val tags = mapOf(vhs.typeId to listOf("glitch", "retro"), glow.typeId to listOf("glow", "light"))
        val list = listOf(vhs, glow, gaussian)
        assertEquals(list, effectsWithTags(list, emptyList()) { tags[it.typeId].orEmpty() })
        assertEquals(listOf(vhs), effectsWithTags(list, listOf("retro")) { tags[it.typeId].orEmpty() })
        assertTrue(effectsWithTags(list, listOf("retro", "glow")) { tags[it.typeId].orEmpty() }.isEmpty())
        val labels = linkedMapOf("glow" to "Brilho", "blur" to "Desfoque", "light" to "Luz", "color" to "Cor de luz")
        assertEquals(listOf("glow"), matchingTags(labels, "BRI"))
        // Começa com o texto antes de só conter.
        assertEquals(listOf("light", "color"), matchingTags(labels, "luz"))
        assertEquals(listOf("color"), matchingTags(labels, "luz", exclude = listOf("light")))
        assertTrue(matchingTags(labels, " ").isEmpty())
    }

    @Test
    fun categoryGridIsAlphabeticalInTheAppLanguage() {
        val names = listOf("Zoom", "água", "Brilho", "Árvore", "brilho alto")
        assertEquals(listOf("água", "Árvore", "Brilho", "brilho alto", "Zoom"), sortedByName(names, java.util.Locale("pt", "BR")) { it })
    }

    @Test
    fun effectTagsComeFromCategoryGroupAndKey() {
        assertEquals(20, EffectTagIds.toSet().size)
        EffectTagIds.forEach { assertTrue("sem rótulo: $it", effectTagLabelRes(it) != null) }
        assertEquals(listOf("glitch", "retro"), effectTags(vhs))
        assertEquals(listOf("text"), effectTags(toolCatalogEntry(EffectTool.Captions, "Legendas")))
        assertEquals(listOf("stylize", "outline", "shadow"), effectTags(fx("aurea.stylize.drop_shadow", "Sombra", "Estilizar")))
        assertEquals(listOf("blur"), effectTags(gaussian))
        assertTrue(effectTags(fx("t.x", "X", "Categoria nova")).isEmpty())
    }
}
