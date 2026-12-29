package com.redcode.im.androidapp.ui.v4

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R

/**
 * 搜索框（原型 `.search`）：高 36、圆角 10、轨道底色，左侧 20dp 搜索图标，占位文字次要色；
 * 有内容时右侧显示清除按钮。外层留白（原型 `.list-head` 左右 16）由调用方决定。
 */
@Composable
fun V4SearchField(
    value: String,
    onValueChange: (String) -> Unit,
    modifier: Modifier = Modifier,
    placeholder: String? = null,
    onSearch: ((String) -> Unit)? = null,
    /** 底色；分组底色页面上用卡片底色（原型 `.cell.gx-searchcell`），默认搜索轨道色。 */
    background: androidx.compose.ui.graphics.Color? = null,
) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    val style = V4Theme.typography.md.copy(color = colors.text)
    Row(
        modifier = modifier
            .fillMaxWidth()
            .height(dimens.searchHeight)
            .background(background ?: colors.controlTrack, RoundedCornerShape(dimens.searchRadius))
            .padding(horizontal = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        V4Icon(R.drawable.v4_ic_search, contentDescription = null, size = dimens.iconSm, tint = colors.textSecondary)
        Box(Modifier.weight(1f), contentAlignment = Alignment.CenterStart) {
            if (value.isEmpty()) {
                Text(placeholder ?: stringResource(R.string.v4_search_hint), style = style, color = colors.textSecondary, maxLines = 1)
            }
            BasicTextField(
                value = value,
                onValueChange = onValueChange,
                singleLine = true,
                textStyle = style,
                cursorBrush = SolidColor(colors.accent),
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
                keyboardActions = KeyboardActions(onSearch = { onSearch?.invoke(value) }),
                modifier = Modifier.fillMaxWidth(),
            )
        }
        if (value.isNotEmpty()) {
            Box(
                Modifier.clickable(remember { MutableInteractionSource() }, indication = null) { onValueChange("") },
            ) {
                V4Icon(R.drawable.v4_ic_x_circle, contentDescription = stringResource(R.string.v4_action_clear), size = dimens.iconSm, tint = colors.textTertiary)
            }
        }
    }
}
