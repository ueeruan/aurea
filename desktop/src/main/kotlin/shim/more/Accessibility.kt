@file:Suppress("unused")

package android.view.accessibility

class AccessibilityManager private constructor() {
    val isEnabled: Boolean get() = false
    val isTouchExplorationEnabled: Boolean get() = false
    // Sempre desligada aqui: nunca há mudança para avisar.
    fun interface AccessibilityStateChangeListener { fun onAccessibilityStateChanged(enabled: Boolean) }
    fun interface TouchExplorationStateChangeListener { fun onTouchExplorationStateChanged(enabled: Boolean) }
    fun addAccessibilityStateChangeListener(listener: AccessibilityStateChangeListener): Boolean = true
    fun removeAccessibilityStateChangeListener(listener: AccessibilityStateChangeListener): Boolean = true
    fun addTouchExplorationStateChangeListener(listener: TouchExplorationStateChangeListener): Boolean = true
    fun removeTouchExplorationStateChangeListener(listener: TouchExplorationStateChangeListener): Boolean = true
    companion object { val app = AccessibilityManager() }
}
