package com.phobos.emulator.ui.cartridge

import android.graphics.Bitmap
import android.net.Uri
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.focusable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.ArrowBack
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalViewConfiguration
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import coil.compose.AsyncImage
import com.phobos.emulator.art.hasArt
import com.phobos.emulator.data.GameKey
import com.phobos.emulator.data.GameMediaDisplay
import com.phobos.emulator.data.GameRecord
import com.phobos.emulator.input.libraryResumeCombo
import com.phobos.emulator.ui.DialogSystemBars
import com.phobos.emulator.ui.DiscChoiceDialog
import com.phobos.emulator.ui.comboLabel
import com.phobos.emulator.ui.GameMenu
import com.phobos.emulator.ui.HoldScreensaver
import com.phobos.emulator.ui.GameMenuItem
import com.phobos.emulator.ui.PhobosAlertDialog
import com.phobos.emulator.ui.RecordStart
import com.phobos.emulator.ui.RunningGame
import com.phobos.emulator.ui.gameMenuItems
import com.phobos.emulator.ui.carts.rememberCartCardFile
import com.phobos.emulator.ui.theme.LocalPhobosTheme
import com.phobos.emulator.ui.theme.neonBloom
import com.phobos.emulator.ui.theme.neonGlow
import com.phobos.emulator.ui.theme.pillShape
import com.phobos.emulator.ui.carts.CartBitmapCache
import com.phobos.emulator.ui.carts.CartLabelSource
import com.phobos.emulator.ui.carts.CartShapes
import com.phobos.emulator.ui.carts.CartThumbnailer
import com.phobos.emulator.ui.carts.CartsEngine
import com.phobos.emulator.ui.carts.ConsoleModels
import com.phobos.emulator.ui.carts.ConsoleSpec
import com.phobos.emulator.util.gameTitle
import com.phobos.emulator.util.romTitle
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import java.io.FileOutputStream

/**
 * The Library in Cartridge's language: blurred art behind, Continue Playing at the top, a carousel of the
 * systems' own media, the selected system's name and marks, then the action pills and controller hints. The
 * existing styled Library remains for the other Appearance effects.
 */
@Composable
fun CartridgeLibraryScreen(
    viewModel: com.phobos.emulator.ui.MainViewModel,
    onSystemClick: (String) -> Unit,
) {
    val context = LocalContext.current
    val settings by viewModel.settings.collectAsState()
    val systems by viewModel.visibleSystems.collectAsState()
    val rows by viewModel.libraryRows.collectAsState()
    val running by viewModel.runningGame.collectAsState()
    val records by viewModel.gameRecords.collectAsState()
    val boxes by viewModel.artBoxes.collectAsState()
    val labels by viewModel.artLabels.collectAsState()
    val loadedTitle by viewModel.loadedTitle.collectAsState()
    val activeControls by viewModel.activeControls.collectAsState()
    val engineAllowed by viewModel.engineAllowed.collectAsState()
    val theme = LocalPhobosTheme.current
    val themeKey = theme.theme.name
    val consoleDioramasOn = settings.consoleDioramas && engineAllowed
    val mediaDisplay = settings.gameMediaDisplay
    val asBox = mediaDisplay == GameMediaDisplay.BOXES_3D
    val cartsEnabled = mediaDisplay != GameMediaDisplay.BOX_ART_2D
    val engineNeeded = (settings.consoleDioramas || cartsEnabled) && engineAllowed
    val engine = remember(engineNeeded) { if (engineNeeded) CartsEngine.get(context) else null }
    val thumbnailer = remember(engine) { engine?.let { CartThumbnailer(context, it) } }
    val bitmapCache = remember { CartBitmapCache(File(context.cacheDir, "cart-render"), 64L * 1024 * 1024) }
    DisposableEffect(thumbnailer) { onDispose { thumbnailer?.release() } }

    val recents = rows?.continuePlaying.orEmpty()
    val allRecords = records.orEmpty()
    val initialSystem = remember(systems, recents) {
        val recent = recents.firstOrNull()?.key?.system
        val recentIndex = if (recent != null) systems.indexOf(recent) else -1
        if (recentIndex >= 0) {
            recentIndex
        } else {
            // A fresh library opens on a familiar console rather than the alphabetical first entry (Arcade).
            val preferred = listOf("Super Famicom", "Famicom", "Mega Drive", "PlayStation", "Nintendo 64", "Game Boy Advance")
            preferred.firstNotNullOfOrNull { name -> systems.indexOf(name).takeIf { it >= 0 } } ?: 0
        }
    }
    var systemIndex by rememberSaveable(systems) { mutableIntStateOf(initialSystem.coerceIn(0, (systems.size - 1).coerceAtLeast(0))) }
    var row by rememberSaveable { mutableIntStateOf(1) }
    var recentIndex by rememberSaveable { mutableIntStateOf(0) }
    var recentsExpanded by rememberSaveable { mutableStateOf(false) }
    val recentsState = rememberLazyListState()
    var overlay by remember { mutableStateOf<Overlay?>(null) }
    var menu by remember { mutableStateOf<MenuState?>(null) }
    var cartOptionsFor by remember { mutableStateOf<GameRecord?>(null) }
    var choosingDisc by remember { mutableStateOf<RecordStart.Ready?>(null) }
    var notFound by remember { mutableStateOf<GameRecord?>(null) }
    var starting by remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()

    LaunchedEffect(systems.size) {
        if (systemIndex > systems.lastIndex) systemIndex = systems.lastIndex.coerceAtLeast(0)
    }
    LaunchedEffect(recents.size) {
        if (recentIndex > recents.lastIndex) recentIndex = recents.lastIndex.coerceAtLeast(0)
    }
    LaunchedEffect(recentIndex, recentsExpanded) {
        if (recentsExpanded) runCatching { recentsState.animateScrollToItem(recentIndex) }
    }
    LaunchedEffect(recents.isEmpty(), recentsExpanded) {
        if (recents.isEmpty() && recentsExpanded) {
            recentsExpanded = false
            if (row == 0) row = 1
        }
    }

    fun start(record: GameRecord) {
        if (starting) return
        starting = true
        scope.launch {
            try {
                when (val next = viewModel.recordStart(record)) {
                    RecordStart.Running -> viewModel.swapBackToGame()
                    RecordStart.SystemPage -> onSystemClick(Uri.encode(record.key.system))
                    RecordStart.NotFound -> notFound = record
                    is RecordStart.Ready -> {
                        if (next.rom.discs.size > 1) choosingDisc = next
                        else viewModel.startFromRow(context, next.system, next.rom)
                    }
                }
            } finally {
                starting = false
            }
        }
    }

    val selectedSystem = systems.getOrNull(systemIndex) ?: systems.firstOrNull()
    val showHeroStage = !(recents.isNotEmpty() && recentsExpanded) && systems.isNotEmpty() && selectedSystem != null
    val liveHero = consoleDioramasOn && engine != null && showHeroStage
    val resumeKey = remember(activeControls) {
        libraryResumeCombo(activeControls.hotkeys)?.let(::comboLabel) ?: "▶"
    }
    val suspendedTitle = suspendedBannerTitle(running?.romName, loadedTitle, settings.consoleDioramas || cartsEnabled)
    val facts = selectedSystem?.let(::factsFor)
    val selectedSpec = selectedSystem?.let(ConsoleModels::specFor)
    val selectedArt = remember(boxes, selectedSystem, recents) {
        val key = recents.firstOrNull { it.key.system == selectedSystem }?.key
            ?: allRecords.firstOrNull { it.key.system == selectedSystem && boxes[it.key] != null }?.key
        key?.let(boxes::get)
    }
    val roomAccent = facts?.color ?: MaterialTheme.colorScheme.primary
    val studioClear = cartoucheClearColor(MaterialTheme.colorScheme.background, roomAccent)

    // A: a short press accepts the focused row, a held press opens its game menu. The timer lives here; the
    // CartridgeHold state is plain so its press/timeout/release rule has a JVM test.
    val holdTimeoutMs = LocalViewConfiguration.current.longPressTimeoutMillis
    val aHold = remember { CartridgeHold() }
    var aHoldJob by remember { mutableStateOf<Job?>(null) }
    var heldRecord by remember { mutableStateOf<GameRecord?>(null) }
    val acceptFocused = rememberUpdatedState {
        when {
            row == 0 && recents.isNotEmpty() -> start(recents[recentIndex.coerceIn(recents.indices)])
            selectedSystem != null -> onSystemClick(Uri.encode(selectedSystem))
        }
    }
    fun cancelAHold() {
        aHoldJob?.cancel()
        aHoldJob = null
        heldRecord = null
        aHold.cancel()
    }
    DisposableEffect(Unit) { onDispose { aHoldJob?.cancel() } }

    val rootFocus = remember { FocusRequester() }
    LaunchedEffect(Unit) { runCatching { rootFocus.requestFocus() } }

    // Cartridge's pad model: two moving rows and a row of actions; A opens, B returns, Start is Settings,
    // Select is the switcher. Touch still does everything on its own.
    Box(
        Modifier
            .fillMaxSize()
            .focusRequester(rootFocus)
            .focusable()
            .onPreviewKeyEvent { event ->
                val native = event.nativeKeyEvent
                val key = native.keyCode
                val back = key == android.view.KeyEvent.KEYCODE_BUTTON_B || key == android.view.KeyEvent.KEYCODE_ESCAPE
                if (overlay != null) {
                    if (event.type == KeyEventType.KeyDown && back) overlay = null
                    return@onPreviewKeyEvent event.type == KeyEventType.KeyDown && back
                }
                if (menu != null || cartOptionsFor != null || choosingDisc != null || notFound != null) {
                    cancelAHold()
                    return@onPreviewKeyEvent false
                }
                if (key == android.view.KeyEvent.KEYCODE_BUTTON_A) {
                    // Only a game in Continue Playing has a menu; the other rows accept on down as before.
                    if (row != 0 || recents.isEmpty()) {
                        if (event.type == KeyEventType.KeyDown) acceptFocused.value()
                        return@onPreviewKeyEvent true
                    }
                    when (native.action) {
                        android.view.KeyEvent.ACTION_DOWN -> {
                            heldRecord = recents.getOrNull(recentIndex)
                            if (aHold.down(native.repeatCount)) {
                                aHoldJob?.cancel()
                                aHoldJob = scope.launch {
                                    delay(holdTimeoutMs)
                                    if (aHold.timeout()) {
                                        aHoldJob = null
                                        heldRecord?.let { menu = MenuState(it, heldA = true) }
                                        heldRecord = null
                                    }
                                }
                            }
                            return@onPreviewKeyEvent true
                        }
                        android.view.KeyEvent.ACTION_UP -> {
                            aHoldJob?.cancel()
                            aHoldJob = null
                            val clicked = aHold.up(native.isCanceled)
                            heldRecord = null
                            if (clicked) acceptFocused.value()
                            return@onPreviewKeyEvent true
                        }
                    }
                    return@onPreviewKeyEvent true
                }
                if (event.type != KeyEventType.KeyDown) return@onPreviewKeyEvent false
                val down = key == android.view.KeyEvent.KEYCODE_DPAD_DOWN
                val up = key == android.view.KeyEvent.KEYCODE_DPAD_UP
                val left = key == android.view.KeyEvent.KEYCODE_DPAD_LEFT
                val right = key == android.view.KeyEvent.KEYCODE_DPAD_RIGHT
                val accept = key == android.view.KeyEvent.KEYCODE_ENTER ||
                    key == android.view.KeyEvent.KEYCODE_NUMPAD_ENTER ||
                    key == android.view.KeyEvent.KEYCODE_DPAD_CENTER
                val startKey = key == android.view.KeyEvent.KEYCODE_BUTTON_START || key == android.view.KeyEvent.KEYCODE_MENU
                val select = key == android.view.KeyEvent.KEYCODE_BUTTON_SELECT || key == android.view.KeyEvent.KEYCODE_TAB
                val favoritesKey = key == android.view.KeyEvent.KEYCODE_BUTTON_Y
                val search = key == android.view.KeyEvent.KEYCODE_BUTTON_X ||
                    key == android.view.KeyEvent.KEYCODE_SEARCH ||
                    key == android.view.KeyEvent.KEYCODE_SLASH
                val shoulderLeft = key == android.view.KeyEvent.KEYCODE_BUTTON_L1
                val shoulderRight = key == android.view.KeyEvent.KEYCODE_BUTTON_R1
                when {
                    up && row == 1 && recents.isNotEmpty() && !recentsExpanded -> {
                        recentsExpanded = true
                        row = 0
                    }
                    down && row == 0 && recentsExpanded -> {
                        recentsExpanded = false
                        row = 1
                    }
                    left && row == 0 && recents.isNotEmpty() -> recentIndex = (recentIndex - 1).coerceAtLeast(0)
                    right && row == 0 && recents.isNotEmpty() -> recentIndex = (recentIndex + 1).coerceAtMost(recents.lastIndex)
                    (left || shoulderLeft) && systems.isNotEmpty() -> {
                        recentsExpanded = false
                        row = 1
                        systemIndex = (systemIndex - 1).mod(systems.size)
                    }
                    (right || shoulderRight) && systems.isNotEmpty() -> {
                        recentsExpanded = false
                        row = 1
                        systemIndex = (systemIndex + 1).mod(systems.size)
                    }
                    accept -> acceptFocused.value()
                    back && (row == 0 || recentsExpanded) -> {
                        recentsExpanded = false
                        row = 1
                    }
                    favoritesKey -> overlay = Overlay.Favorites
                    startKey -> viewModel.navigateTo("settings")
                    select -> overlay = Overlay.Switcher
                    search -> overlay = Overlay.Search
                    else -> return@onPreviewKeyEvent false
                }
                true
            },
    ) {
        CartoucheStudioBackdrop(roomAccent, selectedArt, Modifier.fillMaxSize())
        Column(Modifier.fillMaxSize()) {
            Column(
                Modifier
                    .weight(1f)
                    .fillMaxWidth(),
            ) {
                if (recents.isNotEmpty() && recentsExpanded) {
                    LazyRow(
                        state = recentsState,
                        contentPadding = PaddingValues(horizontal = 20.dp, vertical = 16.dp),
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        items(recents, key = { "${it.key.system}\n${it.key.name}" }) { record ->
                            val cart = if (cartsEnabled) {
                                rememberCartCardFile(
                                    system = record.key.system,
                                    name = record.key.name,
                                    title = cartTitle(record.key.name, record.title, settings.gameTitleDisplay),
                                    labelFile = if (settings.realLabels) labels[record.key] else null,
                                    box = boxes[record.key],
                                    looksJson = settings.cartsLooks,
                                    specialEditions = settings.cartsSpecialEditions,
                                    wearOn = settings.cartsWear,
                                    playTimeMs = record.playTimeMs,
                                    themeKey = themeKey,
                                    faceKey = themeKey,
                                    engraving = settings.cartsEngraving,
                                    thumbnailer = thumbnailer,
                                    cache = bitmapCache,
                                    enabled = cartsEnabled,
                                    asBox = asBox,
                                )
                            } else null
                            val allowBoxFallback = !(cartsEnabled && mediaDisplay == GameMediaDisplay.CARTS_3D && CartShapes.cartShape(record.key.system) != null && thumbnailer != null)
                            val selected = row == 0 && recents.indexOf(record) == recentIndex
                            CartridgeGameTile(
                                record = record,
                                picture = cart,
                                box = boxes[record.key],
                                width = 84.dp,
                                modifier = Modifier
                                    .then(if (selected) Modifier.border(1.dp, MaterialTheme.colorScheme.onBackground.copy(alpha = 0.3f), MaterialTheme.shapes.medium) else Modifier),
                                titleMode = settings.gameTitleDisplay,
                                allowBoxFallback = allowBoxFallback,
                                onClick = { row = 0; recentIndex = recents.indexOf(record); start(record) },
                                onLongClick = { menu = MenuState(record) },
                            )
                        }
                    }
                    Spacer(Modifier.weight(1f))
                } else {
                    if (systems.isEmpty() || selectedSystem == null) {
                        Box(Modifier.weight(1f).fillMaxWidth(), contentAlignment = Alignment.Center) {
                            Text(
                                "No systems found",
                                style = MaterialTheme.typography.titleMedium,
                                color = MaterialTheme.colorScheme.onBackground.copy(alpha = 0.6f),
                            )
                        }
                    } else {
                        val consolePicture = selectedSpec?.modelId?.let {
                            rememberConsolePlate(
                                spec = selectedSpec,
                                size = 384,
                                thumbnailer = thumbnailer,
                                cache = bitmapCache,
                                enabled = settings.consoleDioramas && !liveHero,
                            )
                        }
                        val cartFallbackPicture = if (selectedSpec?.modelId == null) {
                            rememberSystemPlate(
                                system = selectedSystem,
                                size = 320,
                                themeKey = themeKey,
                                thumbnailer = thumbnailer,
                                cache = bitmapCache,
                                enabled = settings.consoleDioramas && !liveHero,
                            )
                        } else null

                        BoxWithConstraints(
                            Modifier
                                .weight(1f)
                                .fillMaxWidth()
                                .then(if (liveHero) Modifier else Modifier.padding(top = 12.dp)),
                            contentAlignment = Alignment.Center,
                        ) {
                            val heroWidth = (maxWidth * 0.78f).coerceIn(280.dp, 680.dp)
                            val heroHeight = (maxHeight * 0.90f).coerceIn(200.dp, 420.dp)
                            CartoucheHeroStage(
                                system = selectedSystem,
                                spec = selectedSpec,
                                live = liveHero,
                                clearColor = studioClear,
                                consolePicture = consolePicture,
                                cartPicture = cartFallbackPicture,
                                modifier = if (liveHero) Modifier.fillMaxSize() else Modifier.size(width = heroWidth, height = heroHeight),
                                platformIconPack = settings.platformIconPack,
                                onClick = {
                                    row = 1
                                    onSystemClick(Uri.encode(selectedSystem))
                                },
                            )
                        }

                        Row(
                            Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 12.dp, vertical = 4.dp)
                                .padding(top = 0.dp, bottom = 2.dp),
                            horizontalArrangement = Arrangement.Center,
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            val step: (Int) -> Unit = { delta ->
                                row = 1
                                systemIndex = (systemIndex + delta).mod(systems.size)
                            }
                            val solid = theme.solid
                            val rawTitle = facts?.system ?: selectedSystem
                            val displayTitle = if (solid?.capitalHeaders == true) rawTitle.uppercase() else rawTitle
                            val baseHeadline = MaterialTheme.typography.headlineMedium.copy(fontWeight = FontWeight.SemiBold)
                            val titleStyle = solid?.titleStyle(baseHeadline) ?: baseHeadline
                            Text(
                                "‹",
                                style = MaterialTheme.typography.headlineMedium,
                                color = MaterialTheme.colorScheme.onBackground.copy(alpha = 0.42f),
                                modifier = Modifier
                                    .clip(CircleShape)
                                    .clickable { step(-1) }
                                    .padding(horizontal = 16.dp, vertical = 4.dp),
                            )
                            Text(
                                displayTitle,
                                style = titleStyle,
                                color = solid?.titleColor(onPanel = false) ?: MaterialTheme.colorScheme.onBackground,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                                modifier = Modifier
                                    .weight(1f, fill = false)
                                    .then(solid?.plate() ?: Modifier)
                                    .clip(MaterialTheme.shapes.small)
                                    .clickable { onSystemClick(Uri.encode(selectedSystem)) }
                                    .then(if (theme.retrowave) Modifier.neonBloom(MaterialTheme.colorScheme.primary) else Modifier)
                                    .padding(horizontal = 12.dp, vertical = 4.dp),
                            )
                            Text(
                                "›",
                                style = MaterialTheme.typography.headlineMedium,
                                color = MaterialTheme.colorScheme.onBackground.copy(alpha = 0.42f),
                                modifier = Modifier
                                    .clip(CircleShape)
                                    .clickable { step(1) }
                                    .padding(horizontal = 16.dp, vertical = 4.dp),
                            )
                        }
                    }
                }
            }
            if (suspendedTitle != null) {
                SuspendedGameBanner(
                    title = suspendedTitle,
                    onCloseGame = viewModel::unloadSystem,
                    modifier = Modifier.padding(horizontal = 16.dp, vertical = 4.dp),
                )
            }
            CartridgeActionHints(
                items = buildList {
                    add(HintAction("←→", "Browse"))
                    if (selectedSystem != null) {
                        add(HintAction("A", "Open") { onSystemClick(Uri.encode(selectedSystem)) })
                    }
                    if (running != null) {
                        add(HintAction(resumeKey, "Resume") { viewModel.swapBackToGame() })
                    }
                    if (recents.isNotEmpty()) {
                        add(
                            HintAction(if (recentsExpanded) "↓" else "↑", "Recent") {
                                recentsExpanded = !recentsExpanded
                                row = if (recentsExpanded) 0 else 1
                            },
                        )
                    }
                    add(HintAction("Y", "Favorites") { overlay = Overlay.Favorites })
                    add(HintAction("Sel", "Switcher") { overlay = Overlay.Switcher })
                    add(HintAction("X", "Search") { overlay = Overlay.Search })
                    add(HintAction("≡", "Settings") { viewModel.navigateTo("settings") })
                    if (liveHero) {
                        add(HintAction("R", "Rotate · Zoom"))
                    }
                },
            )
        }
    }

    overlay?.let { shown ->
        // A dialog, not a sibling Box: it owns the window's focus, so a covered page's tiles cannot be reached
        // with the D-pad and cannot start a game behind the overlay.
        Dialog(
            onDismissRequest = { overlay = null },
            properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false),
        ) {
            DialogSystemBars(settings.fullScreenMode, inGame = false)
            HoldScreensaver()
            CartridgeOverlay(
                overlay = shown,
                records = allRecords,
                recents = recents,
                running = running,
                boxes = boxes,
                labels = labels,
                settings = settings,
                themeKey = themeKey,
                thumbnailer = thumbnailer,
                cache = bitmapCache,
                onClose = { overlay = null },
                onStart = { start(it) },
                onMenu = { menu = MenuState(it) },
            )
        }
    }

    menu?.let { state ->
        val record = state.record
        GameMenu(
            title = cartTitle(record.key.name, record.title, settings.gameTitleDisplay),
            system = record.key.system,
            items = gameMenuItems(
                record,
                artwork = settings.artDownload && hasArt(record.key.system),
                carts = mediaDisplay == GameMediaDisplay.CARTS_3D && CartShapes.cartShape(record.key.system) != null,
            ),
            openedByHeldA = state.heldA,
            fullScreen = settings.fullScreenMode,
            onPick = { item ->
                menu = null
                when (item) {
                    GameMenuItem.ADD_TO_FAVORITES -> viewModel.setFavourite(record.key, true)
                    GameMenuItem.REMOVE_FROM_FAVORITES -> viewModel.setFavourite(record.key, false)
                    GameMenuItem.HIDE_FROM_CONTINUE_PLAYING -> viewModel.hideFromContinuePlaying(record.key)
                    GameMenuItem.REDOWNLOAD_ARTWORK -> viewModel.redownloadArt(record.key, record.title)
                    GameMenuItem.CART_OPTIONS -> cartOptionsFor = record
                }
            },
            onDismiss = { menu = null },
        )
    }
    cartOptionsFor?.let { record ->
        com.phobos.emulator.ui.carts.CartOptionsDialog(
            system = record.key.system,
            romName = record.key.name,
            romTitle = record.title,
            titleMode = settings.gameTitleDisplay,
            looksJson = settings.cartsLooks,
            onSave = viewModel::setCartsLooks,
            onDismiss = { cartOptionsFor = null },
        )
    }
    choosingDisc?.let { ready ->
        DiscChoiceDialog(
            title = romTitle(ready.rom.name),
            discs = ready.rom.discs,
            selected = viewModel.lastDisc(ready.system, ready.rom),
            confirmLabel = "Start",
            fullScreen = settings.fullScreenMode,
            inGame = false,
            onDismiss = { choosingDisc = null },
            onChoose = { disc ->
                choosingDisc = null
                viewModel.startFromRow(context, ready.system, ready.rom, disc)
            },
        )
    }
    notFound?.let { record ->
        PhobosAlertDialog(
            onDismissRequest = { notFound = null },
            title = { DialogSystemBars(settings.fullScreenMode, inGame = false); Text("Game Not Found") },
            text = {
                Text(
                    "Phobos couldn't open ${cartTitle(record.key.name, record.title, settings.gameTitleDisplay)} where it was last found. Its " +
                        "file may have moved or been deleted, or Phobos may no longer reach its folder.",
                )
            },
            confirmButton = {
                TextButton(onClick = { notFound = null; onSystemClick(Uri.encode(record.key.system)) }) {
                    Text("Open ${record.key.system}")
                }
            },
            dismissButton = { TextButton(onClick = { notFound = null }) { Text("Cancel") } },
        )
    }
}

private data class MenuState(val record: GameRecord, val heldA: Boolean = false)

private enum class Overlay { Favorites, Switcher, Search }

/** One system's standalone 3D console/handheld rendered once and cached offscreen. */
@Composable
private fun rememberConsolePlate(
    spec: ConsoleSpec,
    size: Int,
    thumbnailer: CartThumbnailer?,
    cache: CartBitmapCache?,
    enabled: Boolean,
): File? {
    val modelId = spec.modelId ?: return null
    if (!enabled || cache == null) return null
    val key = remember(spec.system, modelId, spec.yawDeg, spec.pitchDeg, size) {
        CartBitmapCache.Key(
            gameId = ("console:" + spec.system).hashCode().toLong(),
            kind = "console:$modelId",
            theme = "cartouche",
            face = "",
            finish = "",
            color = "",
            special = false,
            wear = 0,
            width = size,
            height = size,
            label = "console:$modelId:${spec.yawDeg}:${spec.pitchDeg}",
        )
    }
    var file by remember(key) { mutableStateOf<File?>(null) }
    LaunchedEffect(key) {
        file = withContext(Dispatchers.IO) {
            val thumb = thumbnailer ?: return@withContext cache.cached(key)
            runCatching {
                cache.get(key) { target ->
                    val bitmap = thumb.renderConsole(modelId, size, size, spec.yawDeg, spec.pitchDeg)
                        ?: throw IllegalStateException("no console plate")
                    try {
                        FileOutputStream(target).use { out ->
                            if (!bitmap.compress(Bitmap.CompressFormat.PNG, 100, out)) {
                                throw IllegalStateException("not written")
                            }
                        }
                    } finally {
                        bitmap.recycle()
                    }
                }
            }.getOrNull()
        }
    }
    return file
}

/** One system's media, rendered once and cached offscreen. */
@Composable
private fun rememberSystemPlate(
    system: String,
    size: Int,
    themeKey: String,
    thumbnailer: CartThumbnailer?,
    cache: CartBitmapCache?,
    enabled: Boolean,
): File? {
    val context = LocalContext.current
    val shape = CartShapes.cartShape(system) ?: return null
    if (!enabled || cache == null) return null
    val disc = CartShapes.isDisc(system)
    val key = remember(system, shape, disc, themeKey, size) {
        CartBitmapCache.Key(
            gameId = ("system:" + system).hashCode().toLong(),
            kind = (if (disc) "disc:" else "cart:") + shape,
            theme = themeKey,
            face = themeKey,
            finish = "",
            color = "",
            special = false,
            wear = 0,
            width = size,
            height = size,
            label = "system:$system:${factsFor(system).short}:$themeKey",
        )
    }
    var file by remember(key) { mutableStateOf<File?>(null) }
    LaunchedEffect(key) {
        file = withContext(Dispatchers.IO) {
            val thumb = thumbnailer ?: return@withContext cache.cached(key)
            runCatching {
                cache.get(key) { target ->
                    val label = CartLabelSource.label(context, system, factsFor(system).short, null, null, themeKey)
                    val bitmap = try {
                        thumb.render(shape, disc, size, size, null, 0, label)
                    } finally {
                        label?.recycle()
                    } ?: throw IllegalStateException("no system plate")
                    try {
                        FileOutputStream(target).use { out ->
                            if (!bitmap.compress(Bitmap.CompressFormat.PNG, 100, out)) {
                                throw IllegalStateException("not written")
                            }
                        }
                    } finally {
                        bitmap.recycle()
                    }
                }
            }.getOrNull()
        }
    }
    return file
}

/** Favorites, the game switcher and search, in the same room. */
@Composable
private fun CartridgeOverlay(
    overlay: Overlay,
    records: List<GameRecord>,
    recents: List<GameRecord>,
    running: RunningGame?,
    boxes: Map<GameKey, File>,
    labels: Map<GameKey, File>,
    settings: com.phobos.emulator.data.EmulatorSettings,
    themeKey: String,
    thumbnailer: CartThumbnailer?,
    cache: CartBitmapCache?,
    onClose: () -> Unit,
    onStart: (GameRecord) -> Unit,
    onMenu: (GameRecord) -> Unit,
) {
    val scheme = MaterialTheme.colorScheme
    val theme = LocalPhobosTheme.current
    val solid = theme.solid
    var query by remember { mutableStateOf("") }
    val searchFocus = remember { FocusRequester() }
    LaunchedEffect(overlay) {
        if (overlay == Overlay.Search) runCatching { searchFocus.requestFocus() }
    }
    val shown = remember(overlay, records, recents, query, settings.gameTitleDisplay) {
        when (overlay) {
            Overlay.Favorites -> records.filter { it.favourite }
            Overlay.Switcher -> recents
            Overlay.Search -> if (query.isBlank()) emptyList() else records.filter {
                gameTitle(it.key.name, it.title, settings.gameTitleDisplay).contains(query, ignoreCase = true) ||
                    it.key.system.contains(query, ignoreCase = true)
            }
        }
    }
    Box(
        Modifier
            .fillMaxSize()
            .background(scheme.background.copy(alpha = 0.96f))
            .onPreviewKeyEvent { event ->
                if (event.type != KeyEventType.KeyDown) return@onPreviewKeyEvent false
                val key = event.nativeKeyEvent.keyCode
                if (key == android.view.KeyEvent.KEYCODE_BUTTON_B || key == android.view.KeyEvent.KEYCODE_ESCAPE) {
                    onClose()
                    true
                } else {
                    false
                }
            }
            .clickable(
                interactionSource = remember { MutableInteractionSource() },
                indication = null,
                onClick = {},
            ),
    ) {
        Column(Modifier.fillMaxSize()) {
            BoxWithConstraints(Modifier.fillMaxWidth()) {
                val compact = isCompactCartridgeWidth(maxWidth)
                val searchShape = pillShape()
                val searchFrame = when {
                    solid != null -> solid.panel(searchShape, scheme.surfaceContainerHigh)
                    theme.retrowave -> Modifier
                        .neonGlow(scheme.primary, searchShape, intensity = 0.45f)
                        .clip(searchShape)
                        .background(scheme.surface.copy(alpha = 0.85f))
                        .border(1.dp, scheme.primary.copy(alpha = 0.65f), searchShape)
                    else -> Modifier
                        .clip(searchShape)
                        .background(scheme.onBackground.copy(alpha = 0.07f))
                        .border(1.dp, scheme.onBackground.copy(alpha = 0.12f), searchShape)
                }
                val overlayTitle = when (overlay) {
                    Overlay.Favorites -> "Favorites"
                    Overlay.Switcher -> "Game Switcher"
                    Overlay.Search -> "Search"
                }
                val baseOverlayHeadline = MaterialTheme.typography.headlineSmall.copy(fontWeight = FontWeight.Bold)
                val searchBox: @Composable (Modifier) -> Unit = { fieldModifier ->
                    BasicTextField(
                        value = query,
                        onValueChange = { query = it },
                        singleLine = true,
                        textStyle = MaterialTheme.typography.bodyLarge.copy(color = scheme.onBackground),
                        modifier = fieldModifier
                            .focusRequester(searchFocus)
                            .then(searchFrame)
                            .padding(horizontal = 16.dp, vertical = 10.dp),
                        decorationBox = { inner ->
                            Box {
                                if (query.isEmpty()) {
                                    Text("Search games", color = scheme.onBackground.copy(alpha = 0.45f))
                                }
                                inner()
                            }
                        },
                    )
                }
                if (!compact) {
                    Row(
                        Modifier.fillMaxWidth().padding(horizontal = 20.dp, vertical = 18.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Box(
                            Modifier
                                .size(38.dp)
                                .clip(CircleShape)
                                .background(scheme.onBackground.copy(alpha = 0.07f))
                                .clickable(onClick = onClose),
                            contentAlignment = Alignment.Center,
                        ) { Icon(Icons.AutoMirrored.Rounded.ArrowBack, contentDescription = "Back", tint = scheme.onBackground) }
                        Spacer(Modifier.width(14.dp))
                        Text(
                            if (solid?.capitalHeaders == true) overlayTitle.uppercase() else overlayTitle,
                            style = solid?.titleStyle(baseOverlayHeadline) ?: baseOverlayHeadline,
                            color = scheme.onBackground,
                            modifier = if (theme.retrowave) Modifier.neonBloom(scheme.primary) else Modifier,
                        )
                        Spacer(Modifier.weight(1f))
                        if (overlay == Overlay.Search) {
                            searchBox(Modifier.width(280.dp))
                        }
                    }
                } else {
                    Column(
                        Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 14.dp),
                        verticalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        Row(
                            Modifier.fillMaxWidth(),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Box(
                                Modifier
                                    .size(38.dp)
                                    .clip(CircleShape)
                                    .background(scheme.onBackground.copy(alpha = 0.07f))
                                    .clickable(onClick = onClose),
                                contentAlignment = Alignment.Center,
                            ) { Icon(Icons.AutoMirrored.Rounded.ArrowBack, contentDescription = "Back", tint = scheme.onBackground) }
                            Spacer(Modifier.width(14.dp))
                            Text(
                                if (solid?.capitalHeaders == true) overlayTitle.uppercase() else overlayTitle,
                                style = solid?.titleStyle(baseOverlayHeadline) ?: baseOverlayHeadline,
                                color = scheme.onBackground,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                                modifier = Modifier
                                    .weight(1f)
                                    .then(if (theme.retrowave) Modifier.neonBloom(scheme.primary) else Modifier),
                            )
                        }
                        if (overlay == Overlay.Search) {
                            searchBox(Modifier.fillMaxWidth())
                        }
                    }
                }
            }
            if (overlay == Overlay.Switcher && running != null) {
                Text(
                    "Running: ${romTitle(running.romName)} · ${running.systemName}",
                    style = MaterialTheme.typography.titleMedium,
                    color = scheme.primary,
                    modifier = Modifier.padding(horizontal = 22.dp, vertical = 4.dp),
                )
            }
            if (shown.isEmpty()) {
                Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                    Text(
                        if (overlay == Overlay.Search && query.isBlank()) "Type to search your played games"
                        else "Nothing here yet",
                        color = scheme.onBackground.copy(alpha = 0.55f),
                    )
                }
            } else {
                LazyVerticalGrid(
                    columns = GridCells.Adaptive(132.dp),
                    contentPadding = PaddingValues(20.dp),
                    horizontalArrangement = Arrangement.spacedBy(14.dp),
                    verticalArrangement = Arrangement.spacedBy(16.dp),
                ) {
                    items(shown, key = { "${it.key.system}\n${it.key.name}" }) { record ->
                        val overlayMedia = settings.gameMediaDisplay
                        val overlayAsBox = overlayMedia == GameMediaDisplay.BOXES_3D
                        val overlayCartsEnabled = overlayMedia != GameMediaDisplay.BOX_ART_2D
                        val cart = if (overlayCartsEnabled) {
                            rememberCartCardFile(
                                system = record.key.system,
                                name = record.key.name,
                                title = cartTitle(record.key.name, record.title, settings.gameTitleDisplay),
                                labelFile = if (settings.realLabels) labels[record.key] else null,
                                box = boxes[record.key],
                                looksJson = settings.cartsLooks,
                                specialEditions = settings.cartsSpecialEditions,
                                wearOn = settings.cartsWear,
                                playTimeMs = record.playTimeMs,
                                themeKey = themeKey,
                                faceKey = themeKey,
                                engraving = settings.cartsEngraving,
                                thumbnailer = thumbnailer,
                                cache = cache,
                                enabled = overlayCartsEnabled,
                                asBox = overlayAsBox,
                            )
                        } else null
                        val allowBoxFallback = !(overlayCartsEnabled && overlayMedia == GameMediaDisplay.CARTS_3D && CartShapes.cartShape(record.key.system) != null && thumbnailer != null)
                        CartridgeGameTile(
                            record = record,
                            picture = cart,
                            box = boxes[record.key],
                            width = 132.dp,
                            titleMode = settings.gameTitleDisplay,
                            allowBoxFallback = allowBoxFallback,
                            onClick = { onStart(record) },
                            onLongClick = { onMenu(record) },
                        )
                    }
                }
            }
        }
    }
}
