package com.redcode.im.androidapp.data.translation

import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod

object TranslationAPIEndpoint {
    val translate = APIEndpoint(HTTPMethod.POST, "/translate")
    val status = APIEndpoint(HTTPMethod.GET, "/translate/status")
}
