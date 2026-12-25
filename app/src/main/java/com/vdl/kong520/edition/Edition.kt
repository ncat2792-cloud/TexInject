package com.vdl.kong520.edition

import android.app.Activity
import android.content.Context
import com.vdl.kong520.app.ModuleConfig
import com.vdl.kong520.ui.ResourcePanel
import org.json.JSONArray
import org.json.JSONObject

internal object Edition {
    const val supportsLogin = false
    const val supportsRemoteResources = false
    const val supportsRemoteBranches = false
    const val supportsRemoteWebUi = false
    const val supportsPush = false

    fun initExtras(context: Context, config: ModuleConfig): JSONObject = JSONObject()
    fun isAuthorized(): Boolean = true
    fun initialSession(capabilities: JSONObject): Pair<Boolean, String> =
        true to capabilities.getString("clientVersion")

    fun welcomeTitle(config: ModuleConfig): String = "无尽纹理"
    fun subtitle(config: ModuleConfig): String = ""
    fun exitProcessOnDismiss(config: ModuleConfig): Boolean = false

    fun createLoginHost(
        activity: Activity,
        config: ModuleConfig,
        savedCard: String,
        savedRemember: Boolean,
        onLogin: (String, Boolean) -> Unit,
        onExit: () -> Unit
    ): LoginHost? = null

    fun fetchNotice(): String = "当前版本仅启用本地资源与游戏功能。"
    fun fetchVersion(): JSONObject? = null
    fun fetchBranchNames(): List<String> = emptyList()
    fun downloadBranch(index: Int, ticket: String): JSONObject = error("当前版本不支持此操作")
    fun login(card: String): JSONObject = error("当前版本不支持此操作")

    fun bindPushActivity(activity: Activity) {}
    fun unbindPushActivity(activity: Activity) {}
    fun clearPush() {}
    fun startPushService() {}
    fun pollPushEvents(): JSONArray = JSONArray()
    fun presentPushEvent(event: JSONObject) {}

    fun fetchWatermarkText(): String = "无尽纹理"
    fun probeRemoteWebUiUrl(): String? = null
    fun selectBranch(panel: ResourcePanel) {}
}
