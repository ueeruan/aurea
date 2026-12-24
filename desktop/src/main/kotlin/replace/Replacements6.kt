package com.aurea.aurea

import android.app.Application

/** O Application do Aurea PC: o contexto único do app (pastas, textos, serviços). */
class AureaApplication : Application() {
    override fun onCreate() {
        super.onCreate()
        // Como no Android: a escolha da interface antes da primeira tela. Sem isto a versão iPad abria
        // com a interface antiga, e o estado nascia no meio da primeira composição (queda ao abrir).
        com.aurea.aurea.config.UiV2.carregar(this)
        com.aurea.aurea.engine.DeviceMemoryClass.init(this)
    }
}
