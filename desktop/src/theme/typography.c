#include "typography.h"
#include "fonts.h"

cui_font F_REG = CUI_FONT_BODY, F_MED = CUI_FONT_MEDIUM, F_SEMI = CUI_FONT_MEDIUM;
bool F_SEMI_SYNTH;
bool F_REG_SF;

void typography_load(cui_ctx *ui) {
    chatly_fonts f;
    chatly_fonts_load(ui, &f);
    F_REG_SF = f.regular_is_sf;
    F_SEMI_SYNTH = f.semibold_synth;
    if (f.regular >= 0) F_REG = f.regular;
    if (f.medium >= 0) F_MED = f.medium;
    if (f.semibold >= 0) F_SEMI = f.semibold;
    /* CUI 自带组件（输入框）也用同一套字体 */
    if (f.regular >= 0) cui_font_set_role(ui, CUI_FONT_BODY, f.regular);
    if (f.medium >= 0) cui_font_set_role(ui, CUI_FONT_MEDIUM, f.medium);
}
