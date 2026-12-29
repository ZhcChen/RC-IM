package com.redcode.im.androidapp.data.feedback

import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod

object FeedbackAPIEndpoint {
    val submit = APIEndpoint(HTTPMethod.POST, "/feedbacks")

    /** 019 FR-032：附件签名直传（截图 / 诊断日志）。 */
    val attachmentSignature = APIEndpoint(HTTPMethod.POST, "/feedbacks/attachments/signature")
    val attachmentCommit = APIEndpoint(HTTPMethod.POST, "/feedbacks/attachments/commit")
}
