import java.io.File
import java.util.Properties
import java.util.zip.ZipFile

// =============================================================================
//  Módulo :app — o app Aurea.
//
//  A parte que mais importa aqui é a ASSINATURA. Duas chaves possíveis:
//
//  1. `android/keystore.properties` (Google Play): a CHAVE DE UPLOAD do dono.
//     Modelo documentado em `android/keystore.properties.example`. Vale para
//     o AAB e para o APK com `-PaureaStore=play`; o APK de sideload nunca usa.
//  2. `android/key.properties` (legado, sideload): aponta para a chave de
//     DEBUG da máquina do dono, que assina o Aurea distribuído fora da loja
//     (auditado: o SHA-256 do aurea-release.apk bate com
//     ~/.android/debug.keystore). Sem nenhum dos dois arquivos, o build cai no
//     debug padrão do Gradle, que é a mesma chave.
//
//  O Google Play RECUSA bundle assinado com chave de debug. Por isso
//  `bundleRelease` falha alto quando a assinatura seria de debug, a não ser
//  com `-PallowDebugSigning=true` (só para testar o AAB localmente).
//
//  Ver _identity/signing/IDENTIDADE.md para a auditoria completa.
// =============================================================================

plugins {
    // Só o plugin do Android. A partir do AGP 9 o suporte a Kotlin é EMBUTIDO —
    // aplicar `org.jetbrains.kotlin.android` além dele faz o build falhar com
    // "plugin no longer required". O compilador de Compose também vem junto:
    // basta `buildFeatures.compose = true`.
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
}

// Pedido de AAB (a Play)? Decide a loja e, por ela, a chave.
val pedeBundleRelease = gradle.startParameter.taskNames.any {
    val nome = it.substringAfterLast(':')
    // packageReleaseUniversalApk monta o APK universal A PARTIR do bundle da Play.
    nome == "bundle" || nome == "bundleRelease" || nome == "signReleaseBundle" || nome == "packageReleaseUniversalApk"
}
// Distribuição: "play" (Google Play) ou "sideload" (APK direto). O AAB é sempre
// para a Play; `-PaureaStore=play` gera um APK com o mesmo comportamento para
// testar. Na Play não há a tela que exige abrir o TikTok/Instagram do criador
// nem doação por PIX/PayPal (políticas de pagamentos e de comportamento
// enganoso); o APK de sideload continua como sempre.
val aureaStore = providers.gradleProperty("aureaStore").orNull ?: if (pedeBundleRelease) "play" else "sideload"
require(aureaStore == "play" || aureaStore == "sideload") { "aureaStore invalido: $aureaStore (play ou sideload)" }

val keystoreProperties = Properties()
// Cada loja com a SUA chave (0.2.7): a Play usa a chave de upload
// (keystore.properties); o APK de sideload continua com a chave legada
// (key.properties → debug.keystore do dono), senão quem tem o APK instalado
// não consegue atualizar sem desinstalar — e desinstalar apaga os projetos.
// Os dois arquivos estão no .gitignore.
// 0.3.0: o APK de sideload ainda passa por `tools/sideload_rotation.ps1
// -Mode sign` depois deste build — rotação v3 da chave da 0.2.0 (55bf3cc8…,
// D:\Users\Ruan\.android\debug.keystore) para a de key.properties (d7c008c5…).
// Sem isso, quem tem a 0.2.0 não atualiza (docs/releases/0.3.0.md, "Assinatura").
val keystorePropertiesFile = (if (aureaStore == "play") listOf("keystore.properties") else listOf("key.properties"))
    .map { rootProject.file(it) }
    .firstOrNull { it.exists() }
val temChaveDeRelease = keystorePropertiesFile != null
if (keystorePropertiesFile != null) {
    keystorePropertiesFile.inputStream().use { keystoreProperties.load(it) }
    for (campo in listOf("storeFile", "storePassword", "keyAlias", "keyPassword")) {
        require(!keystoreProperties.getProperty(campo).isNullOrBlank()) {
            "${keystorePropertiesFile.name}: falta '$campo' (veja android/keystore.properties.example)"
        }
    }
}

// Release assinado com a chave de DEBUG? Sem arquivo de chave o release usa o
// debug do Gradle; com key.properties apontando para debug.keystore também.
val releaseComChaveDeDebug = !temChaveDeRelease ||
    keystoreProperties.getProperty("keyAlias") == "androiddebugkey" ||
    File(keystoreProperties.getProperty("storeFile") ?: "").name == "debug.keystore"
val permitirAssinaturaDeDebug = providers.gradleProperty("allowDebugSigning")
    .map { it.toBoolean() }.getOrElse(false)
val mensagemChaveDeDebug = """
    |O bundle release seria assinado com a CHAVE DE DEBUG — o Google Play recusa.
    |Crie a chave de upload e o android/keystore.properties (modelo em
    |android/keystore.properties.example). Só para testar o AAB localmente:
    |  ./gradlew :app:bundleRelease -PallowDebugSigning=true
    """.trimMargin()
// Falha ANTES de compilar o motor (minutos), quando a tarefa pedida é o bundle
// release. A checagem dentro de signReleaseBundle (abaixo) cobre nomes
// abreviados e qualquer outro caminho até o AAB.
if (pedeBundleRelease && releaseComChaveDeDebug && !permitirAssinaturaDeDebug) {
    throw GradleException(mensagemChaveDeDebug)
}

// O app do Play Console foi criado com com.aurea.editor, e a Play não deixa
// trocar o pacote depois. O APK de sideload continua com.aurea.aurea: no
// aparelho são dois apps distintos, cada um com seus projetos.
val aureaApplicationId = if (aureaStore == "play") "com.aurea.editor" else "com.aurea.aurea"
val aureaBetaMigration = providers.gradleProperty("aureaBetaMigration").map(String::toBooleanStrict).getOrElse(false)
require(!aureaBetaMigration || aureaStore != "play") {
    "Beta migration is only available in the direct APK."
}

// Uma ABI por build. `--split-per-abi` produz um APK por arquitetura com um
// nome que não bate com o que a loja espera; aqui o filtro é explícito e o APK
// sai inteiro, com os assets certos.
val aureaAbi = providers.gradleProperty("aureaAbi").orNull
val aureaFFmpegWithX265 = providers.gradleProperty("aureaFFmpegWithX265").map { it.toBoolean() }.getOrElse(false)
val aureaFFmpegRoot = providers.gradleProperty("aureaFFmpegRoot").orNull
    ?: if (aureaFFmpegWithX265) rootProject.file("../build/ffmpeg-gpl/android").absolutePath else null
val aureasAbisPermitidas = setOf("armeabi-v7a", "arm64-v8a", "x86_64")
require(aureaAbi == null || aureaAbi in aureasAbisPermitidas) {
    "aureaAbi invalida: $aureaAbi (esperado: armeabi-v7a, arm64-v8a ou x86_64 — este só para o emulador)"
}
val aureaNativeAbis = aureaAbi?.let { listOf(it) } ?: listOf("arm64-v8a", "armeabi-v7a")

android {
    // The same licensed Roboto used by iOS; Samsung system font paths vary.
    sourceSets.getByName("main").assets.srcDir("../../engine/assets/fonts")
    sourceSets.getByName("main").assets.srcDir("../../engine/assets/model-library")
    sourceSets.getByName("main").assets.srcDir("../../engine/assets/transitions")
    sourceSets.getByName("main").assets.srcDir("../../engine/assets/effect_previews")
    // Quadros reais dos presets de texto (tools/build_text_preset_previews.py).
    sourceSets.getByName("main").assets.srcDir("../../engine/assets/text_presets")
    // Quadros reais dos modelos do editor (tools/build_mockup_previews.py).
    sourceSets.getByName("main").assets.srcDir("../../engine/assets/mockup_previews")
    namespace = "com.aurea.aurea"
    compileSdk = 36
    ndkVersion = "28.2.13676358"

    defaultConfig {
        applicationId = aureaApplicationId
        // Afinidade da MainActivity (AndroidManifest): o pacote de cada distribuição,
        // para o app da Play e o de sideload não dividirem a mesma tarefa.
        manifestPlaceholders["aureaTaskAffinity"] = aureaApplicationId
        manifestPlaceholders["aureaAppLabel"] = "Aurea"

        // 26 (Android 8.0) é o piso: abaixo disso não há AHardwareBuffer nem
        // Vulkan de forma confiável, e o pipeline zero-copy do motor não roda.
        // O Aurea antigo aceitava mais versões porque não usava nenhuma das
        // duas — trocar de piso é consequência da arquitetura nova.
        minSdk = 26
        targetSdk = 36
        versionCode = 2255
        versionName = "2.0.0"

        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"

        // O app carrega a LOCALIZAÇÃO do documento de discovery, não um
        // endereço de servidor. O endereço mora no documento e muda sozinho
        // quando o Colab reinicia — é o que evita ter que colar URL no app.
        buildConfigField(
            "String", "AUREA_DISCOVERY_REPO",
            "\"${project.findProperty("aureaDiscoveryRepo") ?: "ueeruan/aurea"}\"",
        )
        buildConfigField("boolean", "PLAY_STORE", (aureaStore == "play").toString())
        buildConfigField("boolean", "AUREA_BETA_MIGRATION", aureaBetaMigration.toString())
        // UI v2 (teste, docs/rea): a loja nunca mostra a opção; os builds de teste
        // mostram "Interface nova (teste)" nos Ajustes e o "AUREA Beta" já abre com ela.
        // 1.2.0 (13/12/2026): o dono aprovou a UI v2 — a loja abre com ela; os Ajustes voltam à v1.
        buildConfigField("boolean", "UI_V2_AVAILABLE", "true")
        buildConfigField("boolean", "UI_V2_DEFAULT", "true")
        // 0.4.1: login com Google pelo Firebase Auth. Os valores (públicos: id do projeto,
        // id do app, chave de API e o id de cliente Web do OAuth) vêm de
        // android/firebase.properties; sem o arquivo o botão do Google não aparece.
        val firebaseProps = Properties()
        val firebaseFile: File = rootProject.file("firebase.properties")
        if (firebaseFile.isFile) firebaseFile.inputStream().use { input -> firebaseProps.load(input) }
        for ((campo, chave) in listOf(
            "FIREBASE_PROJECT_ID" to "projectId", "FIREBASE_APP_ID" to "appId",
            "FIREBASE_API_KEY" to "apiKey", "FIREBASE_WEB_CLIENT_ID" to "webClientId",
            // 18/11/2026 (AureaMCP fora do app): o número do projeto para o FCM. Opcional:
            // sem ele o app tira do appId (1:<número>:android:…).
            "FIREBASE_SENDER_ID" to "messagingSenderId",
        )) buildConfigField("String", campo, "\"${firebaseProps.getProperty(chave, "").trim()}\"")
        buildConfigField(
            "String", "AUREA_DISCOVERY_BRANCH",
            "\"${project.findProperty("aureaDiscoveryBranch") ?: "main"}\"",
        )

        ndk { abiFilters += aureaNativeAbis }

        externalNativeBuild {
            cmake {
                // Visibilidade oculta (Fase 8I §187): só o que é JNIEXPORT
                // (Java_*, JNI_OnLoad) sai da .so. Antes, ~4300 símbolos do
                // motor inteiro iam para .dynsym/.dynstr (~400 KB por ABI) e
                // toda chamada entre funções do motor passava pela PLT.
                cppFlags += listOf("-std=c++23", "-fno-exceptions", "-fno-rtti",
                                   "-fvisibility=hidden", "-fvisibility-inlines-hidden")
                cFlags += listOf("-fvisibility=hidden")
                arguments += listOf(
                    "-DANDROID_STL=c++_shared",
                    "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
                    "-DAUREA_GPU_GLES=ON",
                )
                if (aureaFFmpegRoot != null) {
                    arguments += "-DAUREA_FFMPEG_ANDROID_ROOT=$aureaFFmpegRoot"
                }
                // Compilador ESSL do host já pronto (opcional): evita reconfigurar
                // engine/build/shader-compilers quando o cache dele é de outra pasta.
                providers.gradleProperty("aureaGlesCompiler").orNull?.let {
                    arguments += "-DAUREA_GLES_COMPILER=$it"
                }
            }
        }
    }

    externalNativeBuild {
        cmake {
            // O motor é COMPARTILHADO com o iOS. O caminho aponta para fora do
            // projeto Android de propósito: é a mesma árvore que o Xcode usa.
            path = file("../../engine/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    signingConfigs {
        if (temChaveDeRelease) {
            create("release") {
                keyAlias = keystoreProperties["keyAlias"] as String
                keyPassword = keystoreProperties["keyPassword"] as String
                // Caminho relativo resolve a partir de android/ (onde mora o
                // .properties), não de android/app/.
                storeFile = rootProject.file(keystoreProperties["storeFile"] as String)
                storePassword = keystoreProperties["storePassword"] as String
                enableV1Signing = true
                enableV2Signing = true
                enableV3Signing = true
            }
        }
    }

    buildTypes {
        release {
            // R8 encolhe a UI e as dependências Java/Kotlin. Os pontos de entrada
            // JNI do motor ficam protegidos em proguard-rules.pro.
            isMinifyEnabled = true
            // Recursos sem referência saem. Tudo que o app usa é referenciado
            // por R.* ou por XML (splash, ícone) — nenhum getIdentifier.
            isShrinkResources = true
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro",
            )
            signingConfig = if (temChaveDeRelease) {
                signingConfigs.getByName("release")
            } else {
                signingConfigs.getByName("debug")
            }
            // Explícito: o Play recusa pacote depurável.
            isDebuggable = false
            // A tabela de símbolos do motor vai DENTRO do AAB (BUNDLE-METADATA,
            // não no APK instalado): o Play Console simboliza os crashes
            // nativos. O mapping do R8 já entra no AAB sozinho.
            ndk { debugSymbolLevel = "SYMBOL_TABLE" }
        }
        debug {
            applicationIdSuffix = ".debug"
            versionNameSuffix = "-debug"
            isDebuggable = true
            // Sem isso, o depurador nativo não enxerga os símbolos do motor
            // quando o crash acontece dentro do C++.
            ndk { debugSymbolLevel = "FULL" }
            buildConfigField("boolean", "UI_V2_AVAILABLE", "true")
        }
        // Connected-test runners can uninstall their target at teardown.
        // Never target the debug app where people keep emulator projects.
        create("uiTest") {
            initWith(getByName("debug"))
            applicationIdSuffix = ".uitest"
            versionNameSuffix = "-uitest"
            matchingFallbacks += "debug"
        }
        // Aurea Alpha: build pessoal do dono para testar o que ainda não foi
        // para o Beta. Pacote próprio (.alpha), instala ao lado do Beta e do
        // debug sem dividir projetos; depurável, então o emulador pula o login.
        create("alpha") {
            initWith(getByName("debug"))
            applicationIdSuffix = ".alpha"
            versionNameSuffix = "-alpha"
            matchingFallbacks += "debug"
            manifestPlaceholders["aureaAppLabel"] = "Aurea Alpha"
        }
        // AUREA Beta (10/12/2026): a UI v2 de teste (docs/rea), ligada desde a primeira
        // abertura. buildType e não productFlavor de propósito: o primeiro flavor
        // renomearia todas as tasks de release (assembleRelease → assembleProdRelease).
        // Pacote próprio (.beta), instala ao lado da loja, do debug e do Alpha.
        create("beta") {
            initWith(getByName("debug"))
            applicationIdSuffix = ".beta"
            versionNameSuffix = "-beta"
            matchingFallbacks += "debug"
            manifestPlaceholders["aureaAppLabel"] = "AUREA Beta"
            buildConfigField("boolean", "UI_V2_DEFAULT", "true")
        }
    }
    testBuildType = "uiTest"

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    buildFeatures {
        compose = true
        prefab = false
        // O app carrega a localizacao do DOCUMENTO de discovery, nao um
        // endereco de servidor. O endereco mora no documento e muda sozinho
        // quando o Colab reinicia.
        buildConfig = true
    }

    packaging {
        jniLibs {
            // A .so do motor é carregada uma vez no processo e não pode ser
            // extraída para um diretório temporário: extrair duplica em disco e
            // o System.loadLibrary falha quando o /data está cheio.
            useLegacyPackaging = false
        }
        resources {
            excludes += "/META-INF/{AL2.0,LGPL2.1}"
        }
    }

    androidResources {
        // A identidade da marca é referenciada por nome de recurso em vários
        // pontos; o encolhimento por nome de arquivo quebraria a splash.
        noCompress += listOf("aurea")
        // Visible transition cards read individual frame atlases from the APK.
        noCompress += "jpgpack"
        // "in" é o código legado do indonésio que o Android ainda usa.
        localeFilters += listOf("en", "pt", "es", "ru", "hi", "id", "in", "ar", "b+zh+Hans")
    }

    lint {
        abortOnError = false
        checkReleaseBuilds = false
    }

    // Google Play (AAB): o app troca de idioma POR DENTRO (ui/i18n/AppLanguage.kt)
    // e a busca de efeitos lê o inglês junto (EffectsHuman.kt). Com a divisão
    // por idioma do bundle, o Play instalaria só o idioma do aparelho e os
    // outros cairiam no português. Densidade e ABI continuam divididas.
    bundle {
        language { enableSplit = false }
    }
}

// The export dependency is compiled from checksum-pinned source for exactly the
// app ABIs. Configuration never falls back to the removed platform exporters.
val nativeLocalProperties = Properties().apply {
    val source = rootProject.file("local.properties")
    if (source.exists()) source.inputStream().use { load(it) }
}
val nativeSdkPath = nativeLocalProperties.getProperty("sdk.dir")
    ?: System.getenv("ANDROID_HOME") ?: System.getenv("ANDROID_SDK_ROOT")
val nativeNdkPath = nativeLocalProperties.getProperty("ndk.dir")
    ?: nativeSdkPath?.let { "$it/ndk/${android.ndkVersion}" }
val ffmpegPython = providers.gradleProperty("aureaPython").getOrElse(
    if (System.getProperty("os.name").startsWith("Windows")) "python" else "python3"
)
val aureaFFmpegCache = providers.gradleProperty("aureaFFmpegCache").orNull
val ffmpegPrepareTasks = aureaNativeAbis.map { abi ->
    tasks.register<Exec>("prepareAureaFFmpeg" + abi.replace("-", "").replace("_", "")) {
        val prefix = File(aureaFFmpegRoot ?: rootProject.file("../build/ffmpeg/android").absolutePath, abi)
        inputs.file(rootProject.file("../tools/build_ffmpeg.py"))
        inputs.file(rootProject.file("../tools/patches/ffmpeg-mediacodec-safety.patch"))
        outputs.files(File(prefix, "lib/libavformat.a"), File(prefix, "lib/libavcodec.a"),
            File(prefix, "lib/libswscale.a"), File(prefix, "lib/libswresample.a"),
            File(prefix, "lib/libavutil.a"), File(prefix, "lib/libopenh264.a"), File(prefix, "lib/libkvazaar.a"),
            File(prefix, "aurea-ffmpeg-build.json"))
        outputs.dir(File(prefix, "licenses"))
        if (aureaFFmpegWithX265) outputs.file(File(prefix, "lib/libx265.a"))
        workingDir(rootProject.file(".."))
        val resolvedNdk = requireNotNull(nativeNdkPath) {
            "Android NDK path is required to build the FFmpeg exporter"
        }
        commandLine(ffmpegPython, rootProject.file("../tools/build_ffmpeg.py").absolutePath,
            "--platform", "android", "--arch", abi, "--ndk", resolvedNdk,
            "--prefix", prefix.absolutePath)
        if (aureaFFmpegCache != null) args("--cache", aureaFFmpegCache)
        if (aureaFFmpegWithX265) args("--with-x265")
    }
}
val nativeExportAssets = layout.buildDirectory.dir("generated/assets/native-export")
val firstNativeExportAbi = aureaAbi ?: "arm64-v8a"
val nativeExportLicensePrefix = File(
    aureaFFmpegRoot ?: rootProject.file("../build/ffmpeg/android").absolutePath,
    "$firstNativeExportAbi/licenses",
)
val stageNativeExportLicenses = tasks.register<Sync>("stageNativeExportLicenses") {
    dependsOn(ffmpegPrepareTasks)
    from(nativeExportLicensePrefix)
    into(nativeExportAssets.map { it.dir("licenses/native-export") })
}
android.sourceSets.getByName("main").assets.srcDir(nativeExportAssets.get().asFile)
// 0.3.2: "Licenças de código aberto" mostra os textos DOS ARQUIVOS (nada
// redigitado). Só os avisos entram no APK — os pesos dos modelos já vêm
// embutidos no motor e não são copiados de novo aqui.
val ossLicenseAssets = layout.buildDirectory.dir("generated/assets/oss-licenses")
val stageOssLicenses = tasks.register<Sync>("stageOssLicenses") {
    val engineAssets = rootProject.file("../engine/assets")
    into(ossLicenseAssets.map { it.dir("licenses/oss") })
    from(File(engineAssets, "licenses"))
    from(File(engineAssets, "ai")) { include("LICENSE*", "NOTICE*"); into("ai") }
    from(File(engineAssets, "rotobrush")) { include("LICENSE*", "NOTICE*"); into("rotobrush") }
    from(File(engineAssets, "character")) { include("LICENSE*", "NOTICE*"); into("ai") }
    from(File(engineAssets, "audio")) { include("LICENSE*", "NOTICE*"); into("ai") }
    from(File(engineAssets, "hyper")) {
        include("**/LICENSE*", "**/NOTICE*", "**/manifest*.json", "**/*.md")
        into("hyper")
    }
}
android.sourceSets.getByName("main").assets.srcDir(ossLicenseAssets.get().asFile)
val pluginGuideAssets = layout.buildDirectory.dir("generated/assets/plugin-guide")
val pluginGuideSource = rootProject.file("../docs/plugins")
val pluginGuideArchive = layout.buildDirectory.file("generated/plugin-guide/Aurea-Plugin-3.2.zip")
val buildPluginGuideArchive = tasks.register<Exec>("buildPluginGuideArchive") {
    inputs.files(fileTree(pluginGuideSource) {
        include("*.md", "tools/*.py", "examples/**")
        exclude("**/*.aureaplugin", "**/__pycache__/**")
    }).withPathSensitivity(PathSensitivity.RELATIVE)
    outputs.file(pluginGuideArchive)
    commandLine(
        ffmpegPython, "-B", File(pluginGuideSource, "tools/build_sdk.py").absolutePath,
        "--output", pluginGuideArchive.get().asFile.absolutePath,
    )
}
val stagePluginGuide = tasks.register<Sync>("stagePluginGuide") {
    from(pluginGuideSource) { include("Pluginv3.1.md", "README.en.md") }
    from(buildPluginGuideArchive)
    into(pluginGuideAssets.map { it.dir("plugin-guide") })
}
android.sourceSets.getByName("main").assets.srcDir(pluginGuideAssets.get().asFile)
tasks.configureEach {
    if (name.startsWith("configureCMake") || name.startsWith("buildCMake")) dependsOn(ffmpegPrepareTasks)
    if (name.startsWith("merge") && name.endsWith("Assets")) dependsOn(stageNativeExportLicenses, stageOssLicenses, stagePluginGuide)
}

dependencies {
    // Optional, local device motion tracking. No Cloud Anchors or location APIs.
    implementation("com.google.ar:core:1.56.0")
    implementation(libs.androidx.core.ktx)
    // Mural (0.4.8): a compra de uma publicação na Google Play.
    implementation(libs.billing.ktx)
    implementation(libs.androidx.lifecycle.runtime.ktx)
    implementation(libs.androidx.lifecycle.viewmodel.compose)
    implementation(libs.androidx.activity.compose)

    implementation(platform(libs.androidx.compose.bom))
    implementation(libs.androidx.compose.ui)
    implementation(libs.androidx.compose.ui.graphics)
    implementation(libs.androidx.compose.ui.tooling.preview)
    implementation(libs.androidx.compose.material3)

    implementation(libs.kotlinx.coroutines.android)
    // 0.4.1: login com Google (Firebase Auth + Credential Manager).
    implementation(platform("com.google.firebase:firebase-bom:33.7.0"))
    implementation("com.google.firebase:firebase-auth")
    // 18/11/2026: AureaMCP fora do app — o push (dados, prioridade alta) que acorda o
    // app fechado para o agente continuar (mcp/McpPushService.kt). Mesmo BoM.
    implementation("com.google.firebase:firebase-messaging")
    implementation("androidx.credentials:credentials:1.3.0")
    implementation("androidx.credentials:credentials-play-services-auth:1.3.0")
    implementation("com.google.android.libraries.identity.googleid:googleid:1.1.1")

    // 0.3.6 Motion Capture (BETA): pose do corpo no aparelho (ML Kit, 33 pontos).
    // Modelos EMBUTIDOS nos AARs (sem download à parte; armeabi-v7a e arm64-v8a):
    // o base no modo reduzido, o accurate no normal (mocap/MocapDetector.kt).
    implementation("com.google.mlkit:pose-detection:18.0.0-beta5")
    implementation("com.google.mlkit:pose-detection-accurate:18.0.0-beta5")

    // 1.1.5: presets por QR. ZXing core (Apache-2.0, Java puro) gera e lê o QR —
    // inclusive de uma imagem da galeria — e o CameraX dá a prévia do leitor.
    // A câmera só abre quando a pessoa toca em "Ler QR" (permissão CAMERA já declarada).
    implementation("com.google.zxing:core:3.5.3")
    implementation("androidx.camera:camera-camera2:1.4.2")
    implementation("androidx.camera:camera-lifecycle:1.4.2")
    implementation("androidx.camera:camera-view:1.4.2")

    debugImplementation(libs.androidx.compose.ui.tooling)

    // 22/11/2026: sem SDK de anúncio nem de consentimento e sem a geração de
    // vídeo por IA (App Set ID) — o dono tirou tudo.
    // GoogleApiHandler can hold the service map during Binder IPC while the
    // supervisor's main-thread Handler waits for it (reported ANR). Keep the
    // documented background-callback fix even when Firebase/ML Kit/Credentials
    // request older transitive libraries. Constraints do not add unused Google components.
    // https://developers.google.com/android/guides/releases#january_12_2026
    constraints {
        implementation(libs.play.services.base) {
            because("Google service-binding callbacks must not share the UI message queue")
        }
        implementation(libs.play.services.basement) {
            because("Use the supervisor with background callbacks enabled by default")
        }
        implementation(libs.play.services.tasks) {
            because("Match the documented 18.10 service-binding dependency family")
        }
    }
    testImplementation(libs.junit)
    androidTestImplementation(platform(libs.androidx.compose.bom))
    androidTestImplementation("androidx.compose.ui:ui-test-junit4")
    androidTestImplementation("androidx.test:runner:1.6.2")
    add("uiTestImplementation", "androidx.compose.ui:ui-test-manifest")
    // Nos testes de JVM o `org.json` do android.jar é só um esqueleto que
    // lança "Stub!": sem isto, qualquer teste que leia um JSON do contrato
    // falharia por motivo que não tem nada a ver com o código testado.
    testImplementation(libs.json)
}

// =============================================================================
//  Indonésio: o catálogo vive em res/values-id (código BCP-47), mas o Android
//  ainda resolve o indonésio pelo código ANTIGO "in" (Locale("id").language ==
//  "in"): só values-id e o app caía no português. Uma cópia gerada em
//  values-in, a cada build, faz o aparelho (e o idioma escolhido em Ajustes)
//  achar as traduções. Edite SEMPRE values-id; a cópia não vai para o git.
// =============================================================================
abstract class AureaIndonesianLegacyRes : DefaultTask() {
    @get:InputDirectory
    abstract val source: DirectoryProperty

    @get:OutputDirectory
    abstract val outputDir: DirectoryProperty

    @TaskAction
    fun copy() {
        val out = outputDir.get().asFile
        out.deleteRecursively()
        val target = File(out, "values-in").apply { mkdirs() }
        source.get().asFile.listFiles { f -> f.isFile && f.name.endsWith(".xml") }?.forEach { it.copyTo(File(target, it.name), overwrite = true) }
    }
}

val aureaIndonesianLegacyRes = tasks.register<AureaIndonesianLegacyRes>("aureaIndonesianLegacyRes") {
    source.set(layout.projectDirectory.dir("src/main/res/values-id"))
}

androidComponents {
    onVariants { variant ->
        variant.sources.res?.addGeneratedSourceDirectory(aureaIndonesianLegacyRes, AureaIndonesianLegacyRes::outputDir)
    }
}

// Rede de segurança da regra da chave de debug: qualquer caminho que chegue à
// assinatura do AAB release (nome abreviado, `bundle`, IDE) para aqui. Só
// valores simples são capturados — compatível com o configuration cache.
tasks.matching { it.name == "signReleaseBundle" }.configureEach {
    val falhar = releaseComChaveDeDebug && !permitirAssinaturaDeDebug
    val mensagem = mensagemChaveDeDebug
    doFirst { if (falhar) throw GradleException(mensagem) }
}

// AGP stages the shared C++ runtime in externalNativeBuildRelease. A manual
// Ninja build alone can leave a validly signed bundle that cannot load Aurea.
val aureaReleaseBundle = layout.buildDirectory.file("outputs/bundle/release/app-release.aab")
tasks.matching { it.name == "bundleRelease" }.configureEach {
    val outputBundle = aureaReleaseBundle
    val targetAbis = aureaNativeAbis
    doLast {
        ZipFile(outputBundle.get().asFile).use { bundle ->
            for (abi in targetAbis) {
                for (library in listOf("libaurea.so", "libc++_shared.so")) {
                    val path = "base/lib/$abi/$library"
                    if ((bundle.getEntry(path)?.size ?: 0) <= 0) {
                        throw GradleException("AAB incompleto: $path ausente. Execute :app:bundleRelease com as tarefas nativas do Gradle.")
                    }
                }
            }
        }
    }
}
