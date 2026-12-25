@file:Suppress("DEPRECATION", "OVERRIDE_DEPRECATION")

package com.vdl.kong520.ui

import android.app.Activity
import android.app.Fragment
import android.content.ActivityNotFoundException
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import java.io.IOException

/** Receives the document URI in a plain game Activity, including the Provider route. */
internal object PackLibraryDocumentPicker {
    private const val REQUEST = 0x4B50
    private const val ID = "pack-library-document-id"
    private const val TAG = "pack-library-document-result"
    private var nextId = 0L
    private var pending: Selection? = null

    private data class Selection(val activity: Activity, val id: Long, val intent: Intent, val finish: (Result<Uri?>) -> Unit)

    fun show(activity: Activity, mime: String = "*/*", finish: (Result<Uri?>) -> Unit) {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = mime
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        launch(activity, intent, finish)
    }

    fun create(activity: Activity, mime: String, name: String, finish: (Result<Uri?>) -> Unit) {
        val intent = Intent(Intent.ACTION_CREATE_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = mime
            putExtra(Intent.EXTRA_TITLE, name)
            addFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION)
        }
        launch(activity, intent, finish)
    }

    private fun launch(activity: Activity, intent: Intent, finish: (Result<Uri?>) -> Unit) {
        if (pending != null) {
            finish(Result.failure(IOException("文件选择器已打开")))
            return
        }
        val selection = Selection(activity, ++nextId, intent, finish)
        pending = selection
        try {
            activity.fragmentManager.beginTransaction().add(ResultFragment().apply {
                arguments = Bundle().apply { putLong(ID, selection.id) }
            }, TAG).commitNow()
        } catch (failure: IllegalStateException) {
            finish(selection.id, Result.failure(failure))
        } catch (failure: SecurityException) {
            finish(selection.id, Result.failure(failure))
        }
    }

    fun cancel(activity: Activity) {
        if (pending?.activity === activity) pending = null
    }

    private fun finish(id: Long, result: Result<Uri?>) {
        val selection = pending?.takeIf { it.id == id } ?: return
        pending = null
        selection.finish(result)
    }

    class ResultFragment : Fragment() {
        private val id get() = arguments?.getLong(ID) ?: 0L

        override fun onCreate(savedInstanceState: Bundle?) {
            super.onCreate(savedInstanceState)
            val selection = pending
            if (selection == null || selection.id != id) {
                removeSelf()
                return
            }
            if (savedInstanceState != null) return
            try {
                startActivityForResult(selection.intent, REQUEST)
            } catch (failure: ActivityNotFoundException) {
                finish(id, Result.failure(failure))
                removeSelf()
            } catch (failure: SecurityException) {
                finish(id, Result.failure(failure))
                removeSelf()
            } catch (failure: IllegalStateException) {
                finish(id, Result.failure(failure))
                removeSelf()
            }
        }

        override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
            super.onActivityResult(requestCode, resultCode, data)
            if (requestCode != REQUEST) return
            val uri = data?.data
            val result = when {
                resultCode != Activity.RESULT_OK -> Result.success(null)
                uri != null -> Result.success(uri)
                else -> Result.failure(IOException("未收到所选文件"))
            }
            finish(id, result)
            removeSelf()
        }

        private fun removeSelf() {
            fragmentManager?.beginTransaction()?.remove(this)?.commitAllowingStateLoss()
        }
    }
}
