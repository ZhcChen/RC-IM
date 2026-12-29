package com.redcode.im.androidapp.data.qr

import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod

object QRAPIEndpoint {
    val createSession = APIEndpoint(HTTPMethod.POST, "/auth/qr/sessions")

    fun session(qrId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.GET, "/auth/qr/sessions/$qrId")

    fun cancel(qrId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/auth/qr/sessions/$qrId/cancel")

    fun confirm(qrId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/auth/qr/sessions/$qrId/confirm")
}
