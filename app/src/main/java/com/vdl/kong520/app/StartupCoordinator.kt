package com.vdl.kong520.app

import android.content.Context
import android.os.Handler
import android.os.Looper
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.NativeHost
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.edition.Edition
import com.vdl.kong520.resources.ResourceCleanup
import com.vdl.kong520.settings.SettingsStore
import org.json.JSONObject
import java.io.IOException
import java.util.concurrent.Executors

internal class StartupCoordinator(context: Context) {
    data class State(
        val initialized: Boolean = false,
        val authorized: Boolean = false,
        val busy: Boolean = false,
        val cancellable: Boolean = false,
        val message: String = "正在加载核心组件…",
        val error: String = "",
        val notice: String = "正在加载公告…",
        val resource: JSONObject? = null,
        val branches: List<String> = emptyList(),
        val version: JSONObject? = null,
        val clientVersion: String = "",
        val launchReady: Boolean = false
    )

    private val context = context.applicationContext
    private val worker = Executors.newFixedThreadPool(2)
    private val main = Handler(Looper.getMainLooper())
    private val settings = SettingsStore.open(this.context)
    private var observer: ((State) -> Unit)? = null
    private var resourceTicket: String? = null
    var state = State()
        private set

    val login get() = settings.login

    fun observe(listener: (State) -> Unit) {
        observer = listener
        listener(state)
    }

    fun detach() { observer = null }

    private fun publish(value: State) {
        if (worker.isShutdown) return
        state = value
        observer?.invoke(value)
    }

    fun initialize() {
        if (state.busy || state.initialized) return
        publish(state.copy(busy = true, message = "正在加载核心组件…", error = ""))
        worker.execute {
            try {
                val capabilities = NativeHost.initialize(context)
                val (authorized, clientVersion) = Edition.initialSession(capabilities)
                val resource = if (authorized) action("resource", "refresh") else null
                main.post {
                    publish(state.copy(initialized = true, authorized = authorized, busy = false,
                        message = "", error = "", resource = resource, clientVersion = clientVersion))
                    loadNotice()
                }
            } catch (error: NativeFailure) {
                main.post { failed(error) }
            } catch (error: IOException) {
                main.post { failed(error) }
            } catch (error: IllegalStateException) {
                main.post { failed(error) }
            } catch (error: LinkageError) {
                main.post { failed(error) }
            }
        }
    }

    fun loadNotice() {
        if (worker.isShutdown) return
        worker.execute {
            val text = Edition.fetchNotice()
            main.post { publish(state.copy(notice = text)) }
        }
    }

    fun login(card: String, remember: Boolean) {
        execute("正在验证…") {
            val result = Edition.login(card)
            if (result.getString("status") != "success") {
                throw IllegalStateException(result.optString("message", "验证失败"))
            }
            settings.saveLogin(card, remember)
            action("resource", "refresh").also { ResourceCleanup.clean(context, NativeHost.config.cleanRules) }
        }
    }

    fun resource(name: String) = execute("正在准备资源…", resourceOperation = true) { ticket ->
        action("resource", name, JSONObject().put("ticket", ticket))
    }

    fun loadBranches() = execute("正在获取资源分支…") {
        val names = Edition.fetchBranchNames()
        main.post { publish(state.copy(branches = names)) }
        nativeData(Native.query("resource", "status"))
    }

    fun downloadBranch(index: Int) = execute("正在下载与部署资源分支…", resourceOperation = true) { ticket ->
        Edition.downloadBranch(index, ticket)
    }

    fun refresh() = execute("正在检查更新…") {
        val resource = action("resource", "refresh")
        val version = Edition.fetchVersion()
        main.post { publish(state.copy(version = version)) }
        resource
    }

    fun launch() = execute("正在准备游戏资源与启动入口…", launch = true) {
        StartupGate.prepareOnWorker()
        nativeData(Native.query("resource", "status"))
    }

    fun cancel() {
        resourceTicket?.let { action("resource", "cancel", JSONObject().put("ticket", it)) }
    }

    fun releaseLaunch(): Boolean {
        if (!state.launchReady) return false
        state = state.copy(launchReady = false)
        return try {
            StartupGate.release()
            true
        } catch (error: NativeFailure) {
            failed(error)
            false
        }
    }

    private fun execute(message: String, launch: Boolean = false, resourceOperation: Boolean = false,
        work: (String) -> JSONObject) {
        if (state.busy) return
        val ticket = if (resourceOperation) {
            try { action("resource", "begin").getString("ticket") }
            catch (error: NativeFailure) { failed(error); return }
        } else ""
        resourceTicket = ticket.takeIf { resourceOperation }
        publish(state.copy(busy = true, message = message, error = ""))
        main.post(progress)
        worker.execute {
            try {
                val resource = work(ticket)
                if (resourceOperation) ResourceCleanup.afterDeployment(context, resource)
                val authorized = StartupGate.authorized()
                main.post {
                    main.removeCallbacks(progress)
                    resourceTicket = null
                    publish(state.copy(authorized = authorized, resource = resource, busy = false, cancellable = false,
                        message = "", launchReady = launch))
                }
            } catch (error: NativeFailure) {
                main.post { failed(error) }
            } catch (error: IOException) {
                main.post { failed(error) }
            } catch (error: IllegalStateException) {
                main.post { failed(error) }
            } catch (error: ClassNotFoundException) {
                main.post { failed(error) }
            } catch (error: LinkageError) {
                main.post { failed(error) }
            } finally {
                if (resourceOperation) action("resource", "cancel", JSONObject().put("ticket", ticket))
            }
        }
    }

    private val progress = object : Runnable {
        override fun run() {
            val resource = nativeData(Native.query("resource", "status"))
            val cancellable = resourceTicket != null
            publish(state.copy(resource = resource, cancellable = cancellable))
            main.postDelayed(this, 250)
        }
    }

    private fun failed(error: Throwable) {
        main.removeCallbacks(progress)
        resourceTicket = null
        val authorized = NativeHost.initialized && StartupGate.authorized()
        publish(state.copy(busy = false, cancellable = false, authorized = authorized,
            launchReady = false, message = "", error = error.message.orEmpty()))
    }

    private fun action(id: String, name: String, arguments: JSONObject = JSONObject()) =
        nativeData(Native.action(id, name, arguments.toString()))

    fun close() {
        observer = null
        main.removeCallbacks(progress)
        if (NativeHost.initialized) cancel()
        worker.shutdown()
    }
}
