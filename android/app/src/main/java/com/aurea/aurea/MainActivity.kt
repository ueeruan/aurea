package com.aurea.aurea

import android.content.Context
import androidx.compose.foundation.layout.fillMaxSize
import android.graphics.Color
import android.os.Bundle
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.viewModels
import androidx.compose.runtime.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.compose.ui.res.stringResource
import android.content.Intent
import android.net.Uri
import androidx.activity.compose.BackHandler
import androidx.compose.runtime.snapshotFlow
import androidx.lifecycle.lifecycleScope
import com.aurea.aurea.conta.ContaEstado
import com.aurea.aurea.conta.ContaViewModel
import com.aurea.aurea.diagnostics.CrashReporter
import com.aurea.aurea.state.Screen
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.AureaApp
import com.aurea.aurea.ui.i18n.AppLanguage
import com.aurea.aurea.ui.i18n.KeepAppLanguage

/**
 * A única Activity. O [EditorStore] é um ViewModel de verdade: sobrevive a
 * mudanças de configuração e o motor é desligado em `onCleared` do ciclo do
 * ViewModel, não no `onDestroy` de uma rotação.
 *
 * 18/11/2026: o editor é do PROCESSO ([AureaApplication.editorStore]) para o
 * agente do AureaMCP continuar com o app fora da tela; sem o serviço do agente,
 * fechar esta Activity solta o editor como antes (onDestroy → releaseEditorIfIdle).
 */
class MainActivity : ComponentActivity() {
    /** 1.1.1: todo toque passa pelo Mostrar toques antes do app (nada é consumido). */
    override fun dispatchTouchEvent(ev: android.view.MotionEvent): Boolean {
        com.aurea.aurea.ui.TouchIndicator.onTouch(ev)
        return super.dispatchTouchEvent(ev)
    }


    private val store: EditorStore by lazy { (application as AureaApplication).editorStore() }

    /** A conta opcional, compartilhada com a Home. */
    private val conta: ContaViewModel by viewModels()

    /**
     * O idioma escolhido entra AQUI — antes de qualquer recurso ser lido.
     *
     * É o gancho mais cedo que existe: a partir daqui `stringResource`,
     * `getString` e a direção de layout do app inteiro resolvem no idioma
     * certo. Trocar o idioma nos Ajustes recria a Activity, e a nova passa por
     * aqui de novo.
     */
    override fun attachBaseContext(newBase: Context) {
        super.attachBaseContext(AppLanguage.wrap(newBase))
    }

    /**
     * Rotação, uiMode, densidade… (`configChanges` do manifesto): a Activity não
     * é recriada e o sistema entrega a configuração DELE, sem o idioma do app.
     * Reaplica o idioma escolhido nos recursos da Activity antes de repassar;
     * o Compose faz o mesmo na raiz (`KeepAppLanguage`).
     */
    override fun onConfigurationChanged(newConfig: android.content.res.Configuration) {
        val fixed = AppLanguage.override(this, newConfig)
        if (fixed != null) {
            // O sistema também volta o Locale padrão do processo para o dele:
            // sem repor, "%.1f".format e o tracking do árabe (AureaType)
            // mudariam no meio da sessão.
            java.util.Locale.setDefault(fixed.locales[0])
            @Suppress("DEPRECATION")
            resources.updateConfiguration(fixed, resources.displayMetrics)
        }
        super.onConfigurationChanged(fixed ?: newConfig)
    }

    /**
     * 1.0.6: TODO seletor do app (`rememberLauncherForActivityResult`: abrir
     * documento, pasta, câmera, criar arquivo…) passa por aqui. Num aparelho
     * sem o app de Arquivos (ou com ele desligado) o `launch` lançava
     * ActivityNotFoundException e fechava o app (OPEN_DOCUMENT no AudioBrowser,
     * build 2222). Agora: aviso na tela e o pedido volta como "cancelado" para
     * quem esperava a resposta (o callback recebe nulo/vazio, como se a pessoa
     * tivesse desistido).
     *
     * Só os pedidos com resposta (requestCode >= 0, os do ActivityResultRegistry):
     * um `startActivity` comum (-1) continua lançando para quem já trata a falha
     * com um caminho alternativo (notas da versão, perfil).
     */
    @Deprecated("Deprecated in Java")
    @Suppress("DEPRECATION")
    override fun startActivityForResult(intent: Intent, requestCode: Int, options: Bundle?) {
        if (requestCode < 0) return super.startActivityForResult(intent, requestCode, options)
        try {
            super.startActivityForResult(intent, requestCode, options)
        } catch (failure: RuntimeException) {
            if (failure !is android.content.ActivityNotFoundException && failure !is SecurityException) throw failure
            android.util.Log.w("Aurea", "nenhum app para ${intent.action}", failure)
            runCatching { store.showToast(getString(R.string.common_no_app_for_action)) }
            // Depois de o launch voltar: quem chamou ainda pode estar marcando "esperando".
            window.decorView.post {
                runCatching { activityResultRegistry.dispatchResult(requestCode, RESULT_CANCELED, null) }
            }
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        // Antes de tudo: a pilha de um crash Java precisa ser gravada mesmo que
        // ele aconteça no primeiro quadro.
        CrashReporter.instalar(this)
        super.onCreate(savedInstanceState)
        (application as AureaApplication).activityCreated()
        // Barras do sistema escuras (o app antigo tinha o véu #0B0F13 sobre o fundo).
        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.dark(Color.TRANSPARENT),
            navigationBarStyle = SystemBarStyle.dark(Color.BLACK),
        )
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        // Bug #2 (abre e fecha): serviços opcionais (tema salvo, config remota,
        // portão do Hyper, conta) nunca derrubam a abertura — sem eles o app
        // segue com os padrões.
        opcional("tema") { com.aurea.aurea.home.HomeViewModel.loadTheme(this) }
        // 0.3.2: config remota assinada (atualização obrigatória, política do AureaHyper, aviso).
        opcional("config") { com.aurea.aurea.config.AppConfigStore.init(this) }
        opcional("hyper") {
            val entitlements = com.aurea.aurea.hyper.HyperEntitlements
            entitlements.init(this)
            // O opt-in é gravado via adb run-as nos pacotes de teste, nunca por um intent.
            if (BuildConfig.DEBUG && packageName in setOf("com.aurea.aurea.uitest", "com.aurea.aurea.debug") && runningOnEmulator()) {
                entitlements.platformUnlocked = java.io.File(filesDir, "unlock-emulator-editor").isFile
            }
        }
        if (savedInstanceState == null) opcional("config") { com.aurea.aurea.config.AppConfigStore.refresh(force = true) }
        // Debug (0.4.6): a cena demo — e QUALQUER teste no emulador — abre direto,
        // sem as telas de boas-vindas, do criador e da conta. Só no build de
        // debug rodando em emulador; release e aparelho de verdade não mudam.
        val recoveryBuild = com.aurea.aurea.config.AppConfigStore.betaMigrationBuild
        val debugReview = BuildConfig.DEBUG && (intent.getStringExtra("aureaDemo") != null || runningOnEmulator())
        // 1.1.1: Mostrar toques (Configurações › Geral) — as bolinhas por cima de tudo.
        opcional("toques") { com.aurea.aurea.ui.TouchIndicator.enabled = com.aurea.aurea.home.HomeViewModel.showTouchesEnabled(this) }
        if (recoveryBuild || debugReview) setContent { WithTouches { KeepAppLanguage { AureaApp(store) } } }
        else setContent { WithTouches { KeepAppLanguage { LanguageWelcome { CreatorWelcome { AureaApp(store, conta) } } } } }

        // UI v2 (teste): passou dos primeiros segundos sem cair (vale também ao recriar a tela).
        lifecycleScope.launch {
            kotlinx.coroutines.delay(3000)
            com.aurea.aurea.config.UiV2.marcarEstavel(applicationContext)
        }
        if (savedInstanceState == null) {
            // Número de cadastrados + revalidação da sessão (com rede; offline, segue dentro).
            opcional("conta") { conta.aoAbrir() }
            // Crash: coleta o que sobrou da sessão anterior; envia quando houver
            // conta (o cadastro avisa do envio antes). Longe da subida do motor.
            lifecycleScope.launch {
                kotlinx.coroutines.delay(3000)
                // Coleta/envio nunca derrubam a abertura: um relatório ou
                // tombstone estranho que lançasse aqui viraria um crash a cada
                // abertura (o histórico do Android sobrevive a limpar o cache).
                withContext(Dispatchers.IO) {
                    runCatching { CrashReporter.coletar(applicationContext) }
                        .onFailure { android.util.Log.w("AureaCrash", "coleta de crash falhou", it) }
                }
                snapshotFlow { conta.estado }.collect { estado ->
                    if (estado is ContaEstado.Dentro) {
                        withContext(Dispatchers.IO) { runCatching { CrashReporter.enviar(applicationContext, conta.sessao()) } }
                    }
                }
            }
        }

        // Debug-only (0.4.6): cena 3D de demonstração no motor real — formas
        // encostadas (oclusão ambiente), sol com sombra, luz pontual e chão.
        store.syncDefaultNames()   // trocar o idioma recria a Activity; o motor continua o mesmo
        // Debug: a bancada de desempenho (diagnostics/PlaybackBench).
        if (BuildConfig.DEBUG) intent.getStringExtra("aureaBench")?.let { label ->
            lifecycleScope.launch { com.aurea.aurea.diagnostics.PlaybackBench(store, label).run() }
        }
        if (BuildConfig.DEBUG && intent.getStringExtra("aureaDemo") == "scene3d") {
            com.aurea.aurea.ui.i18n.AppLanguage.select(this, com.aurea.aurea.ui.i18n.AppLanguage.PT_BR)
            lifecycleScope.launch {
                snapshotFlow { store.engineReady }.first { it }
                store.newProject(1920, 1080, 30f, "Cena 3D demo")
                snapshotFlow { store.screen }.first { it == Screen.Editor }
                kotlinx.coroutines.delay(300)
                fun shape(kind: Int, x: Float, y: Float, z: Float, s: Float, rx: Float, ry: Float) {
                    val id = store.addShape3D(kind)
                    if (id < 0) return
                    store.setTransform(com.aurea.aurea.engine.TrackProperty.POSITION_X, x, id)
                    store.setTransform(com.aurea.aurea.engine.TrackProperty.POSITION_Y, y, id)
                    store.setTransform(com.aurea.aurea.engine.TrackProperty.POSITION_Z, z, id)
                    for (p in listOf(com.aurea.aurea.engine.TrackProperty.SCALE_X, com.aurea.aurea.engine.TrackProperty.SCALE_Y, com.aurea.aurea.engine.TrackProperty.SCALE_Z)) store.setTransform(p, s, id)
                    store.setTransform(com.aurea.aurea.engine.TrackProperty.ROTATION_X, rx, id)
                    store.setTransform(com.aurea.aurea.engine.TrackProperty.ROTATION_Y, ry, id)
                }
                // Shape3DKind: 0 cubo, 1 esfera, 2 cilindro, 5 toro.
                // Espalhadas pela composição, encostando umas nas outras (AO nos contatos).
                shape(0, 960f, 560f, 0f, 1.0f, -15f, 35f)
                shape(1, 560f, 640f, -40f, 0.75f, 0f, 0f)
                shape(2, 1380f, 520f, 80f, 0.8f, 0f, 20f)
                shape(5, 1190f, 760f, -160f, 0.7f, 70f, 15f)
                store.addLight(0)   // sol (direcional, com sombra)
                store.addLight(1)   // luz pontual
                store.addReflectiveFloor()
                store.enterSceneEditor()
                store.updateSceneView(-28f, 16f, 1.7f)
            }
        }

        // Debug-only (0.4.6): a cena da floresta com os modelos que a pessoa pôs em
        // <externo>/files/demo (tank_t-55a.glb, pine_forest.glb, old_bicycle.glb),
        // com sol, oclusão ambiente e neblina com raios de luz.
        if (BuildConfig.DEBUG && intent.getStringExtra("aureaDemo") == "floresta") {
            com.aurea.aurea.ui.i18n.AppLanguage.select(this, com.aurea.aurea.ui.i18n.AppLanguage.PT_BR)
            lifecycleScope.launch {
                snapshotFlow { store.engineReady }.first { it }
                store.newProject(1920, 1080, 30f, "Floresta")
                snapshotFlow { store.screen }.first { it == Screen.Editor }
                kotlinx.coroutines.delay(300)
                val dir = getExternalFilesDir("demo") ?: return@launch
                val engine = store.engineForStress
                val memory = com.aurea.aurea.engine.ModelPlan.memoryNow(this@MainActivity)
                suspend fun model(file: String, name: String, x: Float, y: Float, z: Float, s: Float, ry: Float,
                                  hideMaterials: List<Int> = emptyList()) {
                    val path = java.io.File(dir, file)
                    if (!path.isFile) { android.util.Log.w("AureaDemo", "falta ${path.absolutePath}"); return }
                    val detail = arrayOfNulls<String>(1)
                    val id = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
                        engine.importModel(path.absolutePath, name, detail, com.aurea.aurea.engine.MODEL_QUALITY_ORIGINAL, memory)
                    }
                    android.util.Log.i("AureaDemo", "$file -> $id ${detail[0] ?: ""}")
                    if (id < 0) return
                    store.select(id, openOptions = false)
                    val t = com.aurea.aurea.engine.TrackProperty
                    store.setTransform(t.POSITION_X, x, id)
                    store.setTransform(t.POSITION_Y, y, id)
                    store.setTransform(t.POSITION_Z, z, id)
                    for (p in listOf(t.SCALE_X, t.SCALE_Y, t.SCALE_Z)) store.setTransform(p, s, id)
                    store.setTransform(t.ROTATION_Y, ry, id)
                    // Placas falsas do arquivo (sombra/fumaça pintadas): opacidade 0.
                    for (m in hideMaterials) engine.setMaterialParam(id, m, 3, 0f)
                }
                // Escala do mundo: 1 m = 33 px (com 100 px a câmera ficava dentro da
                // floresta e as texturas do chão e dos pinheiros esticavam em riscos);
                // chão em y ≈ 607. Antes: 1 m = 100 px; chão em y ≈ 740 ("para cima" = −Y),
                // 2 m abaixo do alvo da órbita (o centro da composição). O motor
                // normaliza cada modelo (maior medida = 594 px, pivô no centro da
                // caixa); as escalas vêm das caixas dos arquivos:
                // - pine_forest: pinheiros (10 un.) + disco de chão + céu (esfera de
                //   raio 70,6, centro no chão) → 28,5 = pinheiros de ~12 m;
                // - tanque: 14,2 × 3,1 m com a placa de sombra → 2,4; pivô 1,5 m acima da base;
                // - bicicleta: 16,7 un. para 1,7 m → 0,29; pivô 0,46 m acima da base.
                // Hoje tudo ÷ 3 (9,5 / 0,8 / 0,097; distâncias ao centro também).
                model("pine_forest.glb", "Floresta", 960f, 617f, 0f, 9.5f, 0f)
                model("tank_t-55a.glb", "Tanque", 960f, 556f, 100f, 0.8f, -32f, hideMaterials = listOf(2, 6, 10))
                model("old_bicycle.glb", "Bicicleta", 857f, 591f, -50f, 0.097f, 55f)
                store.addLight(0)                 // sol (direcional com sombra: os feixes)
                store.setSceneSetting(0, 3f)      // luz do dia do estúdio "Céu com sol" (o fundo é o panorama da floresta)
                store.setSceneSetting(9, 1f)      // neblina com raios de luz
                store.setSceneSetting(10, 0.00036f)
                store.setSceneSetting(11, 1.6f)
                if (intent.getStringExtra("ssr") == "0") store.setSceneSetting(12, 0f)
                kotlinx.coroutines.delay(600)   // o import termina de abrir os painéis antes
                store.enterSceneEditor()
                store.updateSceneView(-14f, 12f, 1.05f)
            }
        }

        // Debug-only: exporta um vídeo local (filesDir/playback) e mede o tempo,
        // quadro a quadro, para achar exports lentos. Release não aceita o intent.
        if (BuildConfig.DEBUG && intent.hasExtra("aureaExportTest")) {
            lifecycleScope.launch {
                snapshotFlow { store.engineReady }.first { it }
                val name = intent.getStringExtra("aureaExportTest") ?: return@launch
                val root = java.io.File(filesDir, "playback").canonicalFile
                val media = java.io.File(root, name).canonicalFile
                if (media.parentFile != root || !media.isFile) return@launch
                val side = intent.getIntExtra("testSide", 720)
                store.newProject(1920, 1080, 30f, "Export benchmark")
                snapshotFlow { store.screen }.first { it == Screen.Editor }
                val engine = store.engineForStress
                val id = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
                    engine.importVideo(media.absolutePath, name)
                }
                if (id < 0) { android.util.Log.e("AureaExportTest", "import failed"); return@launch }
                // testEffect=<chave>: o efeito no clipe antes do export (ex.: aurea.hyper.enchance).
                intent.getStringExtra("testEffect")?.let { key ->
                    kotlinx.coroutines.delay(800)
                    store.addEffect(com.aurea.aurea.editor.panels.effectTypeId(key), listOf(id))
                    android.util.Log.i("AureaExportTest", "effect $key on clip $id")
                }
                // testScene=transition: o caso dos relatórios — 2 clipes no corte
                // com transição e shake nos dois.
                if (intent.getStringExtra("testScene") == "transition") {
                    val second = intent.getStringExtra("testSecond") ?: name
                    val media2 = java.io.File(root, second).canonicalFile
                    if (media2.parentFile != root || !media2.isFile) return@launch
                    val id2 = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
                        engine.importVideo(media2.absolutePath, second)
                    }
                    kotlinx.coroutines.delay(800)
                    engine.moveClipToMainTrack(id2)
                    val transition = engine.setCutTransition(id, id2, intent.getIntExtra("testTransition", 1), 15)
                    store.addEffect(com.aurea.aurea.editor.panels.effectTypeId("aurea.distort.shake"), listOf(id, id2))
                    android.util.Log.i("AureaExportTest", "scene: clips $id $id2 transition=$transition " +
                        "duration=${engine.exportDuration(true)}")
                }
                kotlinx.coroutines.delay(1500)
                val out = java.io.File(root, "$name-export.mp4"); out.delete()
                val t0 = android.os.SystemClock.elapsedRealtime()
                val code = engine.startExport(out.absolutePath, side, 0.0, 0, 0)
                android.util.Log.i("AureaExportTest", "start code=$code")
                val buffer = java.nio.ByteBuffer.allocateDirect(4096).order(java.nio.ByteOrder.nativeOrder())
                val prog = com.aurea.aurea.engine.ExportProgress()
                while (code == 0) {
                    kotlinx.coroutines.delay(1000)
                    if (!engine.exportProgress(buffer)) continue
                    prog.readFrom(buffer)
                    android.util.Log.i("AureaExportTest", "t=${(android.os.SystemClock.elapsedRealtime() - t0) / 1000.0}s " +
                        "${prog.framesDone}/${prog.framesTotal} fps=${prog.fps} flags=0x${Integer.toHexString(prog.flags)}")
                    if (prog.finished) break
                }
                android.util.Log.i("AureaExportTest", "COMPLETE result=${prog.result} ${(android.os.SystemClock.elapsedRealtime() - t0) / 1000.0}s ${out.length()} bytes ${prog.message}")
            }
        }
        // Debug-only, locally supplied media. No test intent is accepted by release builds.
        if (BuildConfig.DEBUG && intent.hasExtra("aureaPlaybackTest")) {
            lifecycleScope.launch {
                snapshotFlow { store.engineReady }.first { it }
                val name = intent.getStringExtra("aureaPlaybackTest") ?: return@launch
                val root = java.io.File(filesDir, "playback").canonicalFile
                val media = java.io.File(root, name).canonicalFile
                if (media.parentFile != root || !media.isFile) return@launch
                val fps = intent.getIntExtra("testFps", 30)
                store.newProject(1920, 1080, fps.toFloat(), "Playback benchmark")
                snapshotFlow { store.screen }.first { it == Screen.Editor }
                val engine = store.engineForStress
                val id = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
                    engine.importVideo(media.absolutePath, name)
                }
                if (id < 0) return@launch
                val report = java.io.File(root, "$name-report.jsonl")
                report.writeText("")
                var heartbeatMaxMs = 0L
                val heartbeat = launch {
                    var previous = android.os.SystemClock.elapsedRealtime()
                    while (true) {
                        kotlinx.coroutines.delay(50)
                        val now = android.os.SystemClock.elapsedRealtime()
                        heartbeatMaxMs = maxOf(heartbeatMaxMs, now - previous)
                        previous = now
                    }
                }
                suspend fun record(phase: String, samples: Int) {
                    repeat(samples) {
                        kotlinx.coroutines.delay(1000)
                        val row = org.json.JSONObject()
                            .put("phase", phase).put("elapsedMs", android.os.SystemClock.elapsedRealtime())
                            .put("heartbeatMaxMs", heartbeatMaxMs).put("pssKB", android.os.Debug.getPss())
                            .put("playback", engine.playbackReport())
                        kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { report.appendText(row.toString()+"\n") }
                    }
                }
                kotlinx.coroutines.delay(1500)
                store.toggleRawPlayback()
                store.play()
                record("raw", 12)
                store.seek(3 * fps)
                record("raw-seek", 3)
                store.pause()
                record("raw-paused", 1)
                store.play()
                record("raw-resumed", 3)
                store.pause()
                store.toggleRawPlayback()
                store.setPreviewScale(false, 1, 1)
                store.seek(0)
                store.play()
                record("compositor", 12)
                store.pause()
                heartbeat.cancel()
                report.appendText(org.json.JSONObject().put("complete", true).toString()+"\n")
                android.util.Log.i("AureaPlaybackTest", "COMPLETE $name")
            }
        }

        if (savedInstanceState == null) {
            lifecycleScope.launch {
                snapshotFlow { store.engineReady }.first { it }
                // 0.5.3 (medição): o sistema registra "Fully drawn" no logcat com o
                // tempo da abertura até o motor pronto. Nada muda na tela.
                runCatching { reportFullyDrawn() }
            }
        }
        // Bugs 0.3.4 (importar projeto): aberto por um arquivo do projeto.
        if (savedInstanceState == null && com.aurea.aurea.config.AppConfigStore.betaMigrationAllowsEditing() &&
            !com.aurea.aurea.mcp.AureaMcp.openPairLink(intent?.dataString) &&
            // 1.1.5: aurea://preset/<id> (ou o link /p/<id>) baixa o preset compartilhado por QR.
            !com.aurea.aurea.presets.PresetQr.openLink(intent?.dataString)) importProjectFileFrom(intent)
    }

    // Bugs 0.3.4 (importar projeto): com o app já aberto (singleTask), o
    // arquivo chega aqui.
    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        if (!com.aurea.aurea.config.AppConfigStore.betaMigrationAllowsEditing()) return
        // AureaMCP: aurea://mcp/pair?code=… (página de autorização do agente) preenche o código.
        if (com.aurea.aurea.mcp.AureaMcp.openPairLink(intent.dataString)) return
        // 1.1.5: aurea://preset/<id> (ou https://…/p/<id>) — preset compartilhado por QR.
        if (com.aurea.aurea.presets.PresetQr.openLink(intent.dataString)) return
        importProjectFileFrom(intent)
    }

    /**
     * Bugs 0.3.4 (importar projeto): "Abrir com" / "Compartilhar" um arquivo do
     * projeto (.aureaproj, .aurea, .pjf) entra como projeto NOVO, pelo mesmo
     * caminho de "Importar arquivo do projeto" (o motor diz se é projeto).
     * Antes o filtro do manifesto só conhecia um MIME que ninguém manda e a
     * Activity nem olhava a URI: o arquivo "não importava".
     */
    private fun importProjectFileFrom(intent: Intent?) {
        val uri = projectFileUri(intent) ?: return
        lifecycleScope.launch {
            snapshotFlow { store.engineReady }.first { it }
            if (!com.aurea.aurea.config.AppConfigStore.betaMigrationAllowsEditing()) return@launch
            // 1.0.8: o After Effects (.aep/.aet, .rar, .zip com .aep) chega como
            // octet-stream também: o conteúdo decide para qual importação vai.
            store.openExternalFile(uri)
        }
    }

    private fun projectFileUri(intent: Intent?): Uri? {
        if (intent == null) return null
        val uri = when (intent.action) {
            Intent.ACTION_VIEW -> intent.data
            Intent.ACTION_SEND ->
                if (android.os.Build.VERSION.SDK_INT >= 33) intent.getParcelableExtra(Intent.EXTRA_STREAM, Uri::class.java)
                else @Suppress("DEPRECATION") intent.getParcelableExtra<Uri>(Intent.EXTRA_STREAM)
            else -> null
        } ?: return null
        return uri.takeIf { it.scheme == android.content.ContentResolver.SCHEME_CONTENT }
    }

    override fun onStart() {
        super.onStart()
        CrashReporter.primeiroPlano(this, true)
        opcional("conta") { conta.revalidarSeVencido() }
        // No máximo a cada 30 min (AppConfigStore.MIN_INTERVAL_MS); o prazo do Hyper "free" é recalculado.
        opcional("config") { com.aurea.aurea.config.AppConfigStore.refresh() }
        opcional("hyper") { com.aurea.aurea.hyper.HyperEntitlements.recheck() }
        store.onEnterForeground()
        // AureaMCP: na frente (o serviço do agente só pode começar daqui).
        opcional("mcp") { com.aurea.aurea.mcp.McpAgentHub.markForeground(true) }
    }

    /**
     * Bug #2 (abre e fecha): um serviço OPCIONAL (config remota, conta, Hyper,
     * AureaMCP) que falhe fica no log; o app continua aberto sem ele.
     */
    private inline fun opcional(nome: String, bloco: () -> Unit) {
        try {
            bloco()
        } catch (e: Exception) {
            android.util.Log.w("AureaStart", "serviço opcional falhou ($nome)", e)
        }
    }

    override fun onResume() {
        super.onResume()
        // Um WebView pode ter gravado o resumo de estado do processo por cima
        // da nossa etapa enquanto estava na frente.
        com.aurea.aurea.diagnostics.ExitDiagnostics.reassert(this)
    }

    override fun onPause() {
        // Grava já no onPause (fora da main): arrastar o app para fora dos
        // recentes mata o processo sem esperar pelo onStop.
        store.onLeaving()
        super.onPause()
    }

    override fun onStop() {
        opcional("mcp") { com.aurea.aurea.mcp.McpAgentHub.markForeground(false) }
        store.onEnterBackground()
        CrashReporter.primeiroPlano(this, false)
        super.onStop()
    }

    /**
     * O editor é do processo: fechado de vez (não rotação nem troca de idioma) e sem
     * o serviço do agente, ele sai como antes; com o agente trabalhando fora do app,
     * fica até o serviço terminar (AureaApplication.releaseEditorIfIdle).
     */
    override fun onDestroy() {
        val changing = isChangingConfigurations
        super.onDestroy()
        (application as AureaApplication).activityDestroyed(changing)
    }

    /**
     * Pressão de memória do sistema (Fase 8B §13): o nível vai para o motor,
     * que solta cache na ordem do spec. Nunca o projeto.
     */
    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        store.onTrimMemory(level)
    }

    @Deprecated("Android < 14 ainda chama; equivale a TRIM_MEMORY_COMPLETE")
    override fun onLowMemory() {
        @Suppress("DEPRECATION")
        super.onLowMemory()
        store.onTrimMemory(EditorStore.TRIM_COMPLETE)
    }
}

@Composable
private fun MainActivity.LanguageWelcome(content: @Composable () -> Unit) {
    if (!AppLanguage.needsChoice(this)) { content(); return }
    BackHandler { finish() }
    com.aurea.aurea.ui.theme.AureaTheme {
        Surface(Modifier.fillMaxSize()) {
            Column(Modifier.safeDrawingPadding().verticalScroll(rememberScrollState()).padding(24.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Text("AUREA", style = MaterialTheme.typography.headlineMedium)
                Text("Choose your language · Escolha seu idioma", style = MaterialTheme.typography.titleLarge)
                AppLanguage.entries.forEach { language ->
                    OutlinedButton(onClick = {
                        AppLanguage.select(this@LanguageWelcome, language)
                        recreate()
                    }, modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp)) {
                        Text(if (language == AppLanguage.SYSTEM) stringResource(R.string.settings_language_system) else language.display)
                    }
                }
            }
        }
    }
}

/** Versão do texto de privacidade/termos aceito (o build em que mudou). */
private const val CONSENT_VERSION = 2181
/**
 * 0.5.4 (pedido do dono, 14/11/2026): a tela "siga" volta para TODOS, mesmo quem já
 * seguiu o criador, agora com os perfis do Aurea. Subir este número numa versão nova
 * faz a tela aparecer de novo uma vez.
 */
private const val SOCIAL_VERSION = 54
/** Perfis da tela "siga": criador e Aurea (TikTok e Instagram de cada um). */
private val SocialProfiles = listOf(
    "TikTok @ruanzitwo" to "https://www.tiktok.com/@ruanzitwo",
    "Instagram @ofruanzitwo" to "https://www.instagram.com/ofruanzitwo/",
    "Instagram @aureaediting" to "https://www.instagram.com/aureaediting/",
    "TikTok @aurea.video" to "https://www.tiktok.com/@aurea.video",
)

@Composable
private fun MainActivity.CreatorWelcome(content: @Composable () -> Unit) {
    val prefs = remember { getSharedPreferences("creator_welcome", Context.MODE_PRIVATE) }
    var consent by remember { mutableIntStateOf(prefs.getInt("consent_version", 0)) }
    // Perfis abertos NESTA versão da tela (bits de SocialProfiles); a versão anterior não conta.
    var socialVersion by remember { mutableIntStateOf(prefs.getInt("social_version", 0)) }
    var opened by remember { mutableIntStateOf(if (prefs.getInt("social_version", 0) >= SOCIAL_VERSION) prefs.getInt("opened_v", 0) else 0) }
    val allOpened = (1 shl SocialProfiles.size) - 1
    var error by remember { mutableStateOf(false) }
    // 0.1.7 BETA 3: privacidade + termos com o bonequinho, mostrados uma vez
    // a todos (quem aceitou a versão 2125 vê o texto novo uma vez).
    if (consent < CONSENT_VERSION) {
        BackHandler { finish() }
        MaterialTheme(colorScheme = darkColorScheme()) {
            Surface(Modifier.fillMaxSize()) {
                Column(Modifier.safeDrawingPadding().padding(24.dp)) {
                    Column(Modifier.weight(1f).verticalScroll(rememberScrollState())) {
                        com.aurea.aurea.home.PrivacyMascot(Modifier.align(androidx.compose.ui.Alignment.CenterHorizontally))
                        Spacer(Modifier.height(16.dp))
                        Text(stringResource(R.string.privacy_title), style = MaterialTheme.typography.headlineSmall)
                        Spacer(Modifier.height(8.dp))
                        Text(stringResource(R.string.privacy_body), style = MaterialTheme.typography.bodyLarge)
                        Spacer(Modifier.height(24.dp))
                        Text(stringResource(R.string.consent_title), style = MaterialTheme.typography.titleLarge)
                        Spacer(Modifier.height(8.dp))
                        Text(stringResource(R.string.consent_body), style = MaterialTheme.typography.bodyLarge)
                        Spacer(Modifier.height(12.dp))
                        Text(stringResource(R.string.terms_liability), style = MaterialTheme.typography.bodyLarge)
                    }
                    Spacer(Modifier.height(16.dp))
                    Button(onClick = {
                        prefs.edit().putInt("consent_version", CONSENT_VERSION).apply()
                        consent = CONSENT_VERSION
                    }, modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp)) { Text(stringResource(R.string.consent_accept)) }
                }
            }
        }
        return
    }
    // Já passou pela tela desta versão: segue para o app.
    if (socialVersion >= SOCIAL_VERSION) { content(); return }
    fun done() {
        prefs.edit().putInt("social_version", SOCIAL_VERSION).putInt("opened_v", opened).apply()
        socialVersion = SOCIAL_VERSION
    }
    // Todos os perfis abertos: libera sozinho.
    if (opened == allOpened) { androidx.compose.runtime.LaunchedEffect(Unit) { done() } }
    // Google Play: abrir perfis não pode ser condição para usar o app (política da loja e
    // revisão). Na loja a tela aparece para todos, mas tem "Continuar". O sideload exige abrir.
    val canSkip = BuildConfig.PLAY_STORE
    if (!canSkip) BackHandler { finish() } else BackHandler { done() }
    MaterialTheme(colorScheme = darkColorScheme()) {
        Surface(Modifier.fillMaxSize()) {
            Column(Modifier.safeDrawingPadding().padding(24.dp), verticalArrangement = Arrangement.Center) {
                Text(stringResource(R.string.social_title), style = MaterialTheme.typography.headlineMedium)
                Spacer(Modifier.height(16.dp))
                Text(stringResource(if (canSkip) R.string.social_body_054_store else R.string.social_body_054))
                Spacer(Modifier.height(24.dp))
                SocialProfiles.forEachIndexed { i, profile ->
                    val bit = 1 shl i
                    Button(onClick = {
                        try {
                            startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(profile.second)))
                            opened = opened or bit
                            prefs.edit().putInt("opened_v", opened).apply()
                            error = false
                        } catch (_: android.content.ActivityNotFoundException) {
                            error = true
                        } catch (_: SecurityException) {
                            error = true
                        }
                    }, modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp), enabled = opened and bit == 0) {
                        Text(profile.first)
                    }
                    Spacer(Modifier.height(12.dp))
                }
                if (error) Text(stringResource(R.string.social_open_error), color = MaterialTheme.colorScheme.error)
                if (canSkip) {
                    Spacer(Modifier.height(4.dp))
                    androidx.compose.material3.TextButton(onClick = { done() }, modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp)) {
                        Text(stringResource(R.string.social_continue))
                    }
                }
            }
        }
    }
}

/** Debug: o app roda num emulador do Android (pula as telas de entrada nos testes). */
private fun runningOnEmulator(): Boolean {
    val b = android.os.Build.FINGERPRINT + " " + android.os.Build.MODEL + " " + android.os.Build.HARDWARE + " " + android.os.Build.PRODUCT
    return b.contains("generic", ignoreCase = true) || b.contains("emulator", ignoreCase = true) ||
        b.contains("ranchu", ignoreCase = true) || b.contains("goldfish", ignoreCase = true) ||
        b.contains("sdk_gphone", ignoreCase = true) || b.contains("google_sdk", ignoreCase = true)
}

/** O app com a camada do Mostrar toques por cima (ela não pega toque). */
@androidx.compose.runtime.Composable
private fun WithTouches(content: @androidx.compose.runtime.Composable () -> Unit) {
    androidx.compose.foundation.layout.Box(androidx.compose.ui.Modifier.fillMaxSize()) {
        content()
        com.aurea.aurea.ui.TouchIndicatorOverlay()
    }
}
