package com.aurea.aurea.home

import com.aurea.aurea.ui.theme.AureaSkin
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel

/**
 * Barra superior da Home: menu de ajustes, importação de projetos e conta.
 *
 * [accountMenu]: com login, o avatar abre um menu ancorado (conectado como,
 * sair, excluir); sem login, [onAccount] abre a tela de entrar.
 */
@Composable
internal fun HomeTopBar(
    onMenu: () -> Unit,
    onImportAurea: () -> Unit,
    onImportAe: () -> Unit,
    signedInEmail: String?,
    onAccount: () -> Unit,
    accountMenuOpen: Boolean,
    onDismissAccountMenu: () -> Unit,
    accountMenu: List<MenuEntry>,
) {
    val menuLabel = stringResource(R.string.home_tab_settings)
    var importMenuOpen by remember { mutableStateOf(false) }
    Row(
        Modifier.fillMaxWidth().height(OmegaHomeDims.TopBar)
            .background(AureaColors.HomePage).padding(end = 10.dp).testTag("home.topBar"),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Box(
            Modifier.size(48.dp).testTag("home.menu")
                .semantics { contentDescription = menuLabel }.tocavel(onClick = onMenu),
            contentAlignment = Alignment.Center,
        ) {
            if (AureaSkin.on) Box(Modifier.size(38.dp).background(AureaColors.Chip, CircleShape))
            CupertinoIcon(CupertinoGlyph.LineHorizontal3, if (AureaSkin.on) 19.dp else 21.dp, AureaColors.LightText)
        }
        if (AureaSkin.on) {
            Spacer(Modifier.width(6.dp))
            AureaLogo(30.dp, withBackground = false)
            Spacer(Modifier.width(7.dp))
        }
        Text("Aurea", Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis,
            style = AureaType.of(23f, FontWeight.Bold, color = AureaColors.LightText))
        Box {
            val importLabel = stringResource(R.string.home_project_import)
            Row(
                Modifier.heightIn(min = if (AureaSkin.on) 40.dp else 44.dp).clip(RoundedCornerShape(AureaSkin.radius(11.dp, 22.dp)))
                    .background(if (AureaSkin.on) AureaColors.Chip else AureaColors.LightSurface).testTag("home.import")
                    .semantics { contentDescription = importLabel }.tocavel { importMenuOpen = true }
                    .padding(horizontal = 10.dp),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                CupertinoIcon(CupertinoGlyph.ArrowDownToLine, 16.dp, AureaColors.LightAccentInk)
                Text(importLabel, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    style = AureaType.of(13f, FontWeight.SemiBold, color = AureaColors.LightText),
                    modifier = Modifier.widthIn(max = 93.dp))
            }
            AnchoredMenu(
                expanded = importMenuOpen, onDismiss = { importMenuOpen = false }, width = 276.dp,
                entries = listOf(
                    MenuEntry.Item(stringResource(R.string.home_project_import_aurea),
                        glyph = CupertinoGlyph.DocText, tag = "home.import.aurea", onClick = onImportAurea),
                    MenuEntry.Item(stringResource(R.string.home_project_import_aep),
                        glyph = CupertinoGlyph.Film, tag = "home.import.aep", onClick = onImportAe),
                ),
                alignEnd = true, tag = "home.import.menu",
            )
        }
        Row(Modifier.padding(start = 4.dp), verticalAlignment = Alignment.CenterVertically) {
            // As Novidades continuam abrindo uma vez por versão.
            // 20/12/2026: sem o Início (o destaque tinha o botão das Novidades), o ✦ volta para a barra.
            ReleaseNotesEntry(button = true)
            Box {
                val accountLabel = stringResource(R.string.om_home_account)
                Box(
                    Modifier
                        .size(44.dp)
                        .testTag("home.account")
                        .semantics { contentDescription = signedInEmail?.let { "$accountLabel · $it" } ?: accountLabel }
                        .tocavel(onClick = onAccount),
                    contentAlignment = Alignment.Center,
                ) {
                    HomeAvatar(signedInEmail)
                }
                AnchoredMenu(
                    expanded = accountMenuOpen,
                    onDismiss = onDismissAccountMenu,
                    entries = accountMenu,
                    alignEnd = true,
                    tag = "home.account.menu",
                )
            }
        }
    }
}

/** Avatar de 40 dp: sem login, a pessoa sobre o cinza; com login, a inicial. */
@Composable
private fun HomeAvatar(email: String?) {
    val initial = email?.trim()?.firstOrNull()?.uppercaseChar()
    if (initial == null) {
        Box(Modifier.size(40.dp).padding(if (AureaSkin.on) 1.dp else 5.dp).clip(CircleShape).background(if (AureaSkin.on) AureaColors.Chip else AureaColors.HomeAvatar), contentAlignment = Alignment.Center) {
            CupertinoIcon(CupertinoGlyph.PersonCropCircle, 22.dp, AureaColors.HomeOnAvatar)
        }
    } else {
        Box(
            Modifier.size(40.dp).padding(5.dp).clip(CircleShape).background(AureaColors.LightInk),
            contentAlignment = Alignment.Center,
        ) {
            Text(initial.toString(), style = AureaType.of(15f, FontWeight.W700, 0f, AureaColors.LightOnInk), maxLines = 1)
        }
    }
}

/**
 * Omega home · P0-6: o cabeçalho do modo de seleção, no lugar da barra
 * superior (57 dp): "{n} escolhidos" · "Selecionar todos" (extra D8) · "Cancelar".
 */
@Composable
internal fun HomeSelectionHeader(count: Int, onSelectAll: () -> Unit, onCancel: () -> Unit) {
    Row(
        Modifier
            .fillMaxWidth()
            .height(OmegaHomeDims.TopBar)
            .background(AureaColors.HomePage)
            .padding(horizontal = 16.dp, vertical = 4.dp)
            .testTag("home.selection.header"),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(
            stringResource(R.string.home_selected_chosen, count),
            style = OmegaHomeType.ListTitle,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f).testTag("home.selection.count").semantics { heading() },
        )
        HeaderTextButton(
            stringResource(R.string.home_select_all),
            OmegaHomeType.Small.copy(color = AureaColors.LightAccentInk, fontWeight = FontWeight.W500),
            "home.selection.all",
            onSelectAll,
        )
        HeaderTextButton(stringResource(R.string.common_cancel), OmegaHomeType.Action, "home.selection.cancel", onCancel)
    }
}

/** Botão de texto do cabeçalho: alvo de 48 dp de altura, texto centrado. */
@Composable
private fun HeaderTextButton(label: String, style: androidx.compose.ui.text.TextStyle, tag: String, onClick: () -> Unit) {
    Box(
        Modifier
            .heightIn(min = 48.dp)
            .testTag(tag)
            .tocavel(shrink = 1f, onClick = onClick)
            .padding(horizontal = 8.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(label, style = style, maxLines = 1)
    }
}
