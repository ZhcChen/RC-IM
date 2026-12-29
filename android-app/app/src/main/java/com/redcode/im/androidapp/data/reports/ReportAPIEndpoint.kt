package com.redcode.im.androidapp.data.reports

import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod

object ReportAPIEndpoint {
    val signature: APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/reports/attachments/signature")

    val commit: APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/reports/attachments/commit")

    val create: APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/reports")
}
