package chubby.phone

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp

/** The licenses of everything the app is made of. Each is a file in assets/licenses, called what it is for. */
@Composable
fun Licenses(back: () -> Unit) {
    val assets = LocalContext.current.assets
    var open by rememberSaveable { mutableStateOf<String?>(null) }
    // The lines of the originals are too long for a phone, so only their paragraphs stay.
    val text = remember(open) { open?.let { name -> assets.open("licenses/$name.txt").reader().use { it.readText() }.split(Regex("\n\\s*\n")).map { it.trim().replace(Regex("\\s+"), " ") } }.orEmpty() }
    Box(Modifier.fillMaxSize().safeDrawingPadding(), Alignment.TopCenter) {
        Column(Modifier.widthIn(max = 480.dp).padding(horizontal = 18.dp)) {
            Top(open ?: "Licenses") { if (open == null) back() else open = null }
            // Another page starts at its top.
            key(open) {
                LazyColumn(verticalArrangement = Arrangement.spacedBy(9.dp)) {
                    if (open == null) items(assets.list("licenses")!!.sortedBy { it.lowercase() }.map { it.removeSuffix(".txt") }) { name -> Action(name) { open = name } }
                    else items(text) { Words(it, size = 14, color = Soft) }
                }
            }
        }
    }
}
