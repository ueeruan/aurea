package com.aurea.aurea.editor

import android.app.Application
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.unit.dp
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaTheme
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test

/**
 * Semântica do After Effects na cena 3D: uma track ANIMADA (stopwatch ligado)
 * recebe keyframe no cabeçote quando o objeto é arrastado pelo gizmo — a cena
 * "seca" não pode virar "deslocar a animação inteira". Antes `sceneEditor`
 * forçava `layoutTransform` (sem key) e a pose do quadro 0 mudava junto;
 * agora a regra é `transformWrite` (state/TransformWrite.kt).
 */
class SceneKeyframeTest {
    @get:Rule val compose = createComposeRule()

    private lateinit var store: EditorStore

    private fun openNull(title: String) {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        assertTrue(context.packageName.endsWith(".uitest"))
        var initialized = false
        compose.setContent {
            store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            initialized = true
            val ui = remember { EditorUi() }
            AureaTheme { PreviewStage(store, ui, Modifier.fillMaxWidth().height(320.dp).testTag("scene.stage")) }
        }
        compose.waitUntil(30000) { initialized && store.engineReady }
        compose.runOnIdle { store.newProject(320, 240, 30f, title) }
        compose.waitUntil(15000) { store.project.title == title }
        compose.runOnIdle { store.addNull(true) }
        compose.waitUntil(5000) { store.gizmo != null && store.detail != null }
    }

    private fun seek(frame: Int) {
        compose.runOnIdle { store.seek(frame) }
        compose.waitUntil(5000) { store.playhead == frame && store.detail?.localPlayhead == frame }
    }

    private fun TouchInjectionScope.gizmoPoint(point: Int): Offset {
        val raw = store.gizmo!!.copyOf()
        val mapper = StageMapper().apply { update(width.toFloat(), height.toFloat(), 0f, 320, 240, false) }
        for (i in 0..3) {
            raw[2 * i] = mapper.sx(raw[2 * i])
            raw[2 * i + 1] = mapper.sy(raw[2 * i + 1])
        }
        val tips = GizmoGeometry.tips(raw, 1.dp.toPx())
        return Offset(tips[2 * point], tips[2 * point + 1])
    }

    @Test fun draggingAnAnimatedNullInTheSceneKeysThePlayheadAndKeepsTheFirstPose() {
        openNull("Cena keyframes")
        val id = store.primary!!
        // Losango de Posição no quadro 0: X, Y e Z ficam animados.
        compose.runOnIdle { store.toggleTransformKeyframe(intArrayOf(0, 1, 2)) }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().count { it.time == 0 } == 3 }
        val first = store.keyframes[id]!!.filter { it.property in 0..2 && it.time == 0 }
            .associate { it.property to it.value }
        seek(30)
        compose.runOnIdle { store.enterSceneEditor() }
        compose.waitUntil(5000) { store.sceneEditor && store.gizmo != null }
        // O gizmo é reprojetado pela câmera de navegação no próximo quadro do laço.
        Thread.sleep(400)
        compose.waitForIdle()
        val before = store.detail!!.position
        compose.onNodeWithTag("scene.stage").performTouchInput {
            val tip = gizmoPoint(1)
            val axis = tip - gizmoPoint(0)
            swipe(tip, tip + axis / axis.getDistance() * 36.dp.toPx(), 300)
        }
        compose.waitUntil(5000) { store.detail!!.position != before }
        try {
            compose.waitUntil(5000) {
                store.keyframes[id].orEmpty().filter { it.time == 30 }.map { it.property }.toSet() == setOf(0)
            }
        } catch (error: Throwable) {
            throw AssertionError("Arrastar o nulo animado na cena não marcou keyframe no quadro 30: ${store.keyframes[id]}", error)
        }
        // …e a pose do quadro 0 fica como estava (não é "deslocar a curva inteira").
        compose.runOnIdle {
            val keys = store.keyframes[id]!!
            assertNotEquals("O arrasto deve mover X", before[0], store.detail!!.position[0], 0.01f)
            assertEquals("O gizmo de X deve preservar Y", before[1], store.detail!!.position[1], 0.001f)
            assertEquals("O gizmo de X deve preservar Z", before[2], store.detail!!.position[2], 0.001f)
            for (property in 0..2) {
                assertEquals("A pose inicial não pode mudar no eixo $property", first.getValue(property),
                    keys.single { it.property == property && it.time == 0 }.value, 0.001f)
            }
        }
        // Um arrasto = um passo de desfazer.
        compose.runOnIdle { store.undo() }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().none { it.time == 30 } }
    }

    @Test fun navigatingWithASelectedLayerChangesOnlyTheViewport() {
        openNull("Navegação na cena")
        val id = store.primary!!
        compose.runOnIdle { store.toggleTransformKeyframe(intArrayOf(0, 1, 2)) }
        compose.waitUntil(5000) { store.keyframes[id].orEmpty().count { it.time == 0 } == 3 }
        seek(30)
        compose.runOnIdle { store.enterSceneEditor() }
        compose.waitForIdle()
        val detail = compose.runOnIdle { store.detail!! }
        val before = compose.runOnIdle { store.querySceneView()!! }
        val stage = compose.onNodeWithTag("scene.stage")

        // Começando na alça de X, o segundo dedo assume a navegação.
        stage.performTouchInput {
            val first = gizmoPoint(1)
            val second = first - Offset(90.dp.toPx(), 0f)
            val pan = Offset(-24.dp.toPx(), -32.dp.toPx())
            down(0, first)
            down(1, second)
            updatePointerTo(0, first + pan)
            updatePointerTo(1, second + pan)
            move()
            up(1)
            // Com um dedo restante, não começa uma nova órbita ou um arrasto da alça.
            updatePointerTo(0, first + pan + Offset(0f, -36.dp.toPx()))
            move()
            up(0)
        }
        val panned = compose.runOnIdle { store.querySceneView()!! }
        assertArrayEquals(before.copyOfRange(0, 3), panned.copyOfRange(0, 3), 0.001f)
        assertFalse(before.copyOfRange(4, 7).contentEquals(panned.copyOfRange(4, 7)))

        stage.performTouchInput {
            val a = Offset(width * .35f, height * .5f)
            val b = Offset(width * .65f, height * .5f)
            val pan = Offset(width * .03f, height * .1f)
            val spread = Offset(width * .1f, 0f)
            down(0, a)
            down(1, b)
            updatePointerTo(0, a + pan - spread)
            updatePointerTo(1, b + pan + spread)
            move()
            up(0)
            up(1)
        }
        val closer = compose.runOnIdle { store.querySceneView()!! }
        assertTrue("Afastar os dedos deve aproximar a vista", closer[2] < panned[2])
        assertFalse(panned.copyOfRange(4, 7).contentEquals(closer.copyOfRange(4, 7)))

        stage.performTouchInput {
            val a = Offset(width * .25f, height * .5f)
            val b = Offset(width * .75f, height * .5f)
            val closing = Offset(width * .1f, 0f)
            down(0, a)
            down(1, b)
            updatePointerTo(0, a + closing)
            updatePointerTo(1, b - closing)
            move()
            up(0)
            up(1)
        }
        val farther = compose.runOnIdle { store.querySceneView()!! }
        assertTrue("Juntar os dedos deve afastar a vista", farther[2] > closer[2])

        stage.performTouchInput {
            val origin = gizmoPoint(0)
            swipe(origin, origin + Offset(width * .12f, 0f), 300)
        }
        compose.runOnIdle {
            assertNotEquals("Um dedo deve orbitar sobre o objeto selecionado", farther[0], store.sceneYaw, 0.01f)
            assertEquals(id, store.primary)
            assertEquals(detail.position, store.detail!!.position)
            assertEquals(detail.scale, store.detail!!.scale)
            assertEquals(detail.rotation, store.detail!!.rotation)
            assertTrue(store.keyframes[id].orEmpty().none { it.time == 30 })
        }
    }
}
