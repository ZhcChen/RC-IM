package com.redcode.im.androidapp

import androidx.compose.runtime.Composable
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.ui.i18n.AppLocalization
import com.redcode.im.androidapp.ui.theme.RedCodeTheme

/** Standalone screen fixtures use Chinese labels and need the app localization provider. */
@Composable
fun TestAppTheme(content: @Composable () -> Unit) {
    AppLocalization(AppLanguage.SimplifiedChinese) {
        RedCodeTheme(content = content)
    }
}
