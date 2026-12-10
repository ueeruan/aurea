package com.aurea.aurea.editor.panels

import com.aurea.aurea.engine.TrackKey
import com.aurea.aurea.engine.TrackProperty

/** A size row edits two axes; other shape rows edit one native parameter. */
internal fun shapePanelTimelineFocus(param: Int): List<TrackKey> =
    (if (param == 5 || param == 6) listOf(5, 6) else listOf(param))
        .filter { it in 1..14 }.map { TrackKey(TrackProperty.SHAPE_PARAM, 0, it) }

/**
 * Native queryPuppet contains only active pins: [index, x, y, keyHere]. Pins 0..15 live in the first
 * parameter bank, 16..31 in the second (Puppet.hpp pin_base). 1.1.6: a chosen rig parameter focuses its
 * value track; bend pins also show their angle track.
 */
internal fun puppetPinPositionParam(pin: Int): Int = if (pin < 16) 5 + pin * 3 else 77 + (pin - 16) * 3
internal fun puppetPinAngleParam(pin: Int): Int = 124 + pin * 3
internal fun puppetRigValueParam(param: Int): Int = 321 + param * 2

internal fun puppetPanelTimelineFocus(effect: Int, selectedPin: Int, pins: FloatArray, rigParam: Int = -1,
                                      bendPins: Set<Int> = emptySet()): List<TrackKey> {
    if (effect < 0) return emptyList()
    if (rigParam in 0..7) return listOf(TrackKey(TrackProperty.EFFECT_PARAM, effect, puppetRigValueParam(rigParam) * 4))
    val active = pins.asList().chunked(4).filter { it.size == 4 }
        .mapNotNull { row -> row[0].takeIf { it.isFinite() && it == it.toInt().toFloat() }?.toInt() }
        .filter { it in 0..31 }.distinct()
    val chosen = if (selectedPin in active) listOf(selectedPin) else active
    return chosen.flatMap { pin ->
        val position = puppetPinPositionParam(pin) * 4
        val keys = listOf(TrackKey(TrackProperty.EFFECT_PARAM, effect, position), TrackKey(TrackProperty.EFFECT_PARAM, effect, position + 1))
        if (pin in bendPins) keys + TrackKey(TrackProperty.EFFECT_PARAM, effect, puppetPinAngleParam(pin) * 4) else keys
    }
}
