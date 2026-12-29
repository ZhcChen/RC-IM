/* 三种编译版本的对外身份（022 T060），见 edition.h。 */
#include "edition.h"

#include "chatly_core.h"

void app_edition_identity_for(int edition, app_edition_identity *out) {
    switch (edition) {
    case CC_EDITION_ES:
        *out = (app_edition_identity){ CC_EDITION_ES, "Chatly ES", "es", "-西语固定版" };
        break;
    case CC_EDITION_ZH:
        *out = (app_edition_identity){ CC_EDITION_ZH, "Chatly 中文特供版", "zh", "-中文特供版" };
        break;
    default:
        *out = (app_edition_identity){ CC_EDITION_NORMAL, "Chatly", "", "" };
        break;
    }
}

void app_edition_identity_build(app_edition_identity *out) {
    app_edition_identity_for(cc_edition_from_name(cc_build_edition()), out);
}
