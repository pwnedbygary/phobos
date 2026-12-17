package com.phobos.emulator.util

import com.phobos.emulator.data.GameTitleDisplay

private val extension = Regex("""\.[A-Za-z0-9]{1,5}$""")

/**
 * A ROM file's name without its extension ("Knuckles' Chaotix (USA).zip" → "Knuckles' Chaotix
 * (USA)"). Only a short run of letters and digits after the last dot counts, so a title such as
 * "Dr. Mario" keeps its dot.
 */
fun romTitle(fileName: String): String = fileName.replace(extension, "").ifEmpty { fileName }

/**
 * True when [text] contains any CJK or Hangul characters (Han, Hiragana, Katakana, Hangul).
 */
internal fun hasNonLatinScript(text: String): Boolean {
    var i = 0
    while (i < text.length) {
        val cp = text.codePointAt(i)
        when (Character.UnicodeScript.of(cp)) {
            Character.UnicodeScript.HAN,
            Character.UnicodeScript.HIRAGANA,
            Character.UnicodeScript.KATAKANA,
            Character.UnicodeScript.HANGUL -> return true
            else -> Unit
        }
        i += Character.charCount(cp)
    }
    return false
}

/**
 * A running game's name, as the pause menu and lists show it, according to [mode]:
 * - [GameTitleDisplay.ENGLISH]: the disc's own title if non-blank and without CJK/Hangul script,
 *   else the ROM filename without its extension.
 * - [GameTitleDisplay.UNTRANSLATED]: the disc's own title if non-blank, else the ROM filename
 *   without its extension.
 * - [GameTitleDisplay.FILENAME]: always the ROM filename without its extension.
 */
fun gameTitle(
    fileName: String,
    discTitle: String?,
    mode: GameTitleDisplay = GameTitleDisplay.ENGLISH,
): String = displayTitle(romTitle(fileName), discTitle, mode)

private val discNumber = Regex("""\s*[(\[]\s*(?:disc|disk|cd)\s*\d+(?:\s*of\s*\d+)?\s*[)\]]""", RegexOption.IGNORE_CASE)

/**
 * A game's title without its disc number ("Metal Gear Solid (USA) (Disc 1) (Rev 1)" → "Metal Gear
 * Solid (USA) (Rev 1)"), so all of a game's discs share one memory card.
 */
fun withoutDiscNumber(title: String): String = title.replace(discNumber, "").trim().ifEmpty { title }
