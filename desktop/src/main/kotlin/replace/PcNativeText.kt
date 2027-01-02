package com.aurea.aurea.editor

/**
 * Aurea PC: no Android, `nativeCanvas` é o android.graphics.Canvas; aqui é o Canvas do
 * Skia. O texto do gizmo (GizmoStage.gizmoWord) passa pelo Canvas do shim.
 */
internal fun org.jetbrains.skia.Canvas.drawText(text: String, x: Float, y: Float, paint: android.graphics.Paint) =
    android.graphics.Canvas(this).drawText(text, x, y, paint)
