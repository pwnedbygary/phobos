package com.phobos.emulator.ui.theme

/**
 * Additional dark-only colorways from the Linux desktop and community theme collections.
 * Every palette here is strictly dark ([Palette.isDark] is always true); light variants such
 * as Catppuccin Latte, Kanagawa Lotus, Ayu Light or Solarized Light are intentionally omitted.
 */
object DarkPalettes {
    private fun dark(
        background: Long,
        foreground: Long,
        primary: Long,
        secondary: Long,
        tertiary: Long,
        error: Long,
        success: Long,
        warning: Long,
        raised: Long? = null,
        backgroundAlt: Long? = null,
        subtle: Long? = null,
        muted: Long? = null,
    ) = Palette(
        isDark = true,
        background = background,
        foreground = foreground,
        primary = primary,
        secondary = secondary,
        tertiary = tertiary,
        error = error,
        success = success,
        warning = warning,
        raised = raised,
        backgroundAlt = backgroundAlt,
        subtle = subtle,
        muted = muted,
    )

    // ---- Community palette collection (dark entries only) ----

    val Adw = dark(
        0xFF1D1D1D, 0xFFFFFFFF, 0xFFE01B24, 0xFF33D17A, 0xFF3584E4,
        0xFFFF6B6B, 0xFF33D17A, 0xFFF8E45C,
        raised = 0xFF2D2D2D, backgroundAlt = 0xFF141414, subtle = 0xFFD0D0D0, muted = 0xFF6A6A6A,
    )

    val AdwGreen = dark(
        0xFF1E241E, 0xFFEFF5EF, 0xFF57E389, 0xFF26A269, 0xFF99C1F1,
        0xFFFF7B63, 0xFF57E389, 0xFFF8E45C,
        raised = 0xFF2C352C, backgroundAlt = 0xFF141914, subtle = 0xFFC8D6C8, muted = 0xFF667366,
    )

    val Alpenglow = dark(
        0xFF16131B, 0xFFE8E1EE, 0xFFFF8E6E, 0xFFC792EA, 0xFF7FDBCA,
        0xFFFF5370, 0xFFA6E3A1, 0xFFFFD580,
        raised = 0xFF24202C, backgroundAlt = 0xFF0F0D13, subtle = 0xFFC9BFD6, muted = 0xFF5F576B,
    )

    val Atuel = dark(
        0xFF1A1420, 0xFFE6DDF2, 0xFFC77DFF, 0xFFFF6FB5, 0xFF6CD4FF,
        0xFFFF5C7A, 0xFF7EE787, 0xFFFFD166,
        raised = 0xFF282031, backgroundAlt = 0xFF120E17, subtle = 0xFFC8BDD9, muted = 0xFF655873,
    )

    val Aura = dark(
        0xFF15141B, 0xFFEDECEE, 0xFFA277FF, 0xFF61FFCA, 0xFFFFCA85,
        0xFFFF6B8B, 0xFF61FFCA, 0xFFFFCA85,
        raised = 0xFF21202B, backgroundAlt = 0xFF0E0D13, subtle = 0xFFC6C4CC, muted = 0xFF5C5A68,
    )

    val AyuMirage = dark(
        0xFF1F2430, 0xFFCBCCC6, 0xFFFFCC66, 0xFF5CCFE6, 0xFFD4BFFF,
        0xFFF28779, 0xFFBAE67E, 0xFFFFA759,
        raised = 0xFF2A3040, backgroundAlt = 0xFF1A1F29, subtle = 0xFFA6A8AD, muted = 0xFF707A8C,
    )

    val BirdsOfParadise = dark(
        0xFF15191E, 0xFFE4E7EB, 0xFFFFB454, 0xFF47E0A0, 0xFF63B3ED,
        0xFFFF6B6B, 0xFF8CE99A, 0xFFFFD43B,
        raised = 0xFF21272E, backgroundAlt = 0xFF0E1115, subtle = 0xFFC2C8CF, muted = 0xFF5E6771,
    )

    val Breeze = dark(
        0xFF232629, 0xFFFCFCFC, 0xFF3DAEE9, 0xFF9B59B6, 0xFF27AE60,
        0xFFED1515, 0xFF27AE60, 0xFFF67400,
        raised = 0xFF31363A, backgroundAlt = 0xFF1A1C1E, subtle = 0xFFD6D8DA, muted = 0xFF6B7177,
    )

    val CatppuccinMocha = dark(
        0xFF1E1E2E, 0xFFCDD6F4, 0xFFCBA6F7, 0xFF89DCEB, 0xFFF5C2E7,
        0xFFF38BA8, 0xFFA6E3A1, 0xFFF9E2AF,
        raised = 0xFF313244, backgroundAlt = 0xFF181825, subtle = 0xFFA6ADC8, muted = 0xFF6C7086,
    )

    val CatppuccinMacchiato = dark(
        0xFF24273A, 0xFFCAD3F5, 0xFFC6A0F6, 0xFF8BD5CA, 0xFFF5BDE6,
        0xFFED8796, 0xFFA6DA95, 0xFFEED49F,
        raised = 0xFF363A4F, backgroundAlt = 0xFF1E2030, subtle = 0xFFA5ADCB, muted = 0xFF6E738D,
    )

    val CatppuccinFrappe = dark(
        0xFF303446, 0xFFC6D0F5, 0xFFCA9EE6, 0xFF99D1DB, 0xFFF4B8E4,
        0xFFE78284, 0xFFA6D189, 0xFFE5C890,
        raised = 0xFF414559, backgroundAlt = 0xFF292C3C, subtle = 0xFFA5ADCE, muted = 0xFF737994,
    )

    val MochaMauve = dark(
        0xFF1E1E2E, 0xFFCDD6F4, 0xFFCBA6F7, 0xFFB4BEFE, 0xFF89DCEB,
        0xFFF38BA8, 0xFFA6E3A1, 0xFFF9E2AF,
        raised = 0xFF313244, backgroundAlt = 0xFF181825, subtle = 0xFFA6ADC8, muted = 0xFF6C7086,
    )

    val MochaPeach = dark(
        0xFF1E1E2E, 0xFFCDD6F4, 0xFFFAB387, 0xFFF5C2E7, 0xFF89DCEB,
        0xFFF38BA8, 0xFFA6E3A1, 0xFFF9E2AF,
        raised = 0xFF313244, backgroundAlt = 0xFF181825, subtle = 0xFFA6ADC8, muted = 0xFF6C7086,
    )

    val MochaTeal = dark(
        0xFF1E1E2E, 0xFFCDD6F4, 0xFF94E2D5, 0xFF74C7EC, 0xFFCBA6F7,
        0xFFF38BA8, 0xFFA6E3A1, 0xFFF9E2AF,
        raised = 0xFF313244, backgroundAlt = 0xFF181825, subtle = 0xFFA6ADC8, muted = 0xFF6C7086,
    )

    val MochaPink = dark(
        0xFF1E1E2E, 0xFFCDD6F4, 0xFFF5C2E7, 0xFFCBA6F7, 0xFF89DCEB,
        0xFFF38BA8, 0xFFA6E3A1, 0xFFF9E2AF,
        raised = 0xFF313244, backgroundAlt = 0xFF181825, subtle = 0xFFA6ADC8, muted = 0xFF6C7086,
    )

    val MochaSky = dark(
        0xFF1E1E2E, 0xFFCDD6F4, 0xFF89DCEB, 0xFF74C7EC, 0xFFCBA6F7,
        0xFFF38BA8, 0xFFA6E3A1, 0xFFF9E2AF,
        raised = 0xFF313244, backgroundAlt = 0xFF181825, subtle = 0xFFA6ADC8, muted = 0xFF6C7086,
    )

    val MochaGreen = dark(
        0xFF1E1E2E, 0xFFCDD6F4, 0xFFA6E3A1, 0xFF94E2D5, 0xFFF9E2AF,
        0xFFF38BA8, 0xFFA6E3A1, 0xFFF9E2AF,
        raised = 0xFF313244, backgroundAlt = 0xFF181825, subtle = 0xFFA6ADC8, muted = 0xFF6C7086,
    )

    val MochaFlamingo = dark(
        0xFF1E1E2E, 0xFFCDD6F4, 0xFFF2CDCD, 0xFFF5C2E7, 0xFF89B4FA,
        0xFFF38BA8, 0xFFA6E3A1, 0xFFF9E2AF,
        raised = 0xFF313244, backgroundAlt = 0xFF181825, subtle = 0xFFA6ADC8, muted = 0xFF6C7086,
    )

    val CherryBlossom = dark(
        0xFF1A1217, 0xFFF5E6EE, 0xFFFF87B7, 0xFFC8A2FF, 0xFFE0B3FF,
        0xFFFF5C8A, 0xFF8CE99A, 0xFFFFD580,
        raised = 0xFF2A1D25, backgroundAlt = 0xFF120C10, subtle = 0xFFD8C5D0, muted = 0xFF6F5A66,
    )

    val Chocolatada = dark(
        0xFF1B1412, 0xFFF2E5DC, 0xFFD9A066, 0xFFE0A458, 0xFF81B29A,
        0xFFE76F51, 0xFF81B29A, 0xFFF2CC8F,
        raised = 0xFF2B211D, backgroundAlt = 0xFF120D0C, subtle = 0xFFD8C8BC, muted = 0xFF75635A,
    )

    val CoralAndSea = dark(
        0xFF101A22, 0xFFE3EEF3, 0xFFFF7F6E, 0xFF3DD6D0, 0xFFF6C177,
        0xFFFF5C5C, 0xFF5EE6B8, 0xFFFFD166,
        raised = 0xFF1A2934, backgroundAlt = 0xFF0A1117, subtle = 0xFFC2D4DD, muted = 0xFF58707E,
    )

    val CreamDark = dark(
        0xFF1C1917, 0xFFF4EEE6, 0xFFE8C39E, 0xFFA3B18A, 0xFFD4A5A5,
        0xFFE07A7A, 0xFFA3B18A, 0xFFE9C46A,
        raised = 0xFF2B2623, backgroundAlt = 0xFF12100E, subtle = 0xFFD6CFC6, muted = 0xFF736C65,
    )

    val CreamEspresso = dark(
        0xFF17110E, 0xFFEFE3D6, 0xFFD4A373, 0xFFBC6C25, 0xFFCCD5AE,
        0xFFD96C5F, 0xFFA7C957, 0xFFE9C46A,
        raised = 0xFF261D17, backgroundAlt = 0xFF0F0B08, subtle = 0xFFD2C4B5, muted = 0xFF6E6055,
    )

    val Cyberpunk = dark(
        0xFF0D0221, 0xFFFDF6E3, 0xFFFF2A9D, 0xFF05D9E8, 0xFFF9F871,
        0xFFFF3864, 0xFF00FF9F, 0xFFFFD300,
        raised = 0xFF1A0B35, backgroundAlt = 0xFF070114, subtle = 0xFFD8CBE8, muted = 0xFF5A4A75,
    )

    val CyberpunkScarlet = dark(
        0xFF12050A, 0xFFFFE9EC, 0xFFFF3B5C, 0xFFFFB86C, 0xFF8BE9FD,
        0xFFFF1744, 0xFF69F0AE, 0xFFFFD54F,
        raised = 0xFF210E15, backgroundAlt = 0xFF0A0306, subtle = 0xFFDCC4C9, muted = 0xFF684E56,
    )

    val Doomed = dark(
        0xFF141414, 0xFFE8E6E3, 0xFFFF4D6D, 0xFFA78BFA, 0xFF4ADE80,
        0xFFFF4D6D, 0xFF4ADE80, 0xFFFACC15,
        raised = 0xFF212121, backgroundAlt = 0xFF0C0C0C, subtle = 0xFFC7C4C0, muted = 0xFF62605D,
    )

    val Everdeer = dark(
        0xFF12211A, 0xFFE3F2E8, 0xFF7EE787, 0xFF58A6FF, 0xFFF2CC60,
        0xFFFF7B72, 0xFF7EE787, 0xFFF2CC60,
        raised = 0xFF1D3328, backgroundAlt = 0xFF0B1610, subtle = 0xFFC0D6C8, muted = 0xFF587264,
    )

    val EverforestDarkHard = dark(
        0xFF272E33, 0xFFD3C6AA, 0xFFA7C080, 0xFF83C092, 0xFFE69875,
        0xFFE67E80, 0xFFA7C080, 0xFFDBBC7F,
        raised = 0xFF3A4248, backgroundAlt = 0xFF1E2326, subtle = 0xFF9DA9A0, muted = 0xFF7A8478,
    )

    val EverforestDarkSoft = dark(
        0xFF333C43, 0xFFD3C6AA, 0xFFA7C080, 0xFF83C092, 0xFFE69875,
        0xFFE67E80, 0xFFA7C080, 0xFFDBBC7F,
        raised = 0xFF434F55, backgroundAlt = 0xFF293136, subtle = 0xFF9DA9A0, muted = 0xFF859289,
    )

    val Fen = dark(
        0xFF171A1F, 0xFFE6E9EF, 0xFF7AA2F7, 0xFFBB9AF7, 0xFF7DCFFF,
        0xFFF7768E, 0xFF9ECE6A, 0xFFE0AF68,
        raised = 0xFF232832, backgroundAlt = 0xFF101216, subtle = 0xFFC4C9D4, muted = 0xFF5D6472,
    )

    val FlexokiDark = dark(
        0xFF100F0F, 0xFFCECDC3, 0xFFD0A215, 0xFF4385BE, 0xFF8B7EC8,
        0xFFD14D41, 0xFF879A39, 0xFFDA702C,
        raised = 0xFF1C1B1A, backgroundAlt = 0xFF0B0A0A, subtle = 0xFFB7B5AC, muted = 0xFF6F6E69,
    )

    val Frutilla = dark(
        0xFF1A1418, 0xFFF3E6EC, 0xFFFF5C8A, 0xFFFF9EBB, 0xFF7CE0C3,
        0xFFFF4D6D, 0xFF7CE0C3, 0xFFFFD166,
        raised = 0xFF292026, backgroundAlt = 0xFF120D10, subtle = 0xFFD8C7D0, muted = 0xFF705E67,
    )

    val Garnet = dark(
        0xFF1A0F12, 0xFFF4E6E9, 0xFFE05A4F, 0xFFF2A65A, 0xFFB388EB,
        0xFFFF5C5C, 0xFF7BC67E, 0xFFF2C14E,
        raised = 0xFF291A1E, backgroundAlt = 0xFF120A0C, subtle = 0xFFD8C4C8, muted = 0xFF705860,
    )

    // ---- Classic Linux / open-source dark themes ----

    val Nord = dark(
        0xFF2E3440, 0xFFD8DEE9, 0xFF88C0D0, 0xFF81A1C1, 0xFFB48EAD,
        0xFFBF616A, 0xFFA3BE8C, 0xFFEBCB8B,
        raised = 0xFF3B4252, backgroundAlt = 0xFF242933, subtle = 0xFFC0C8D6, muted = 0xFF4C566A,
    )

    val NordPolar = dark(
        0xFF1F242D, 0xFFECEFF4, 0xFF8FBCBB, 0xFF88C0D0, 0xFF5E81AC,
        0xFFBF616A, 0xFFA3BE8C, 0xFFD08770,
        raised = 0xFF2E3440, backgroundAlt = 0xFF171B22, subtle = 0xFFD8DEE9, muted = 0xFF4C566A,
    )

    val TokyoNight = dark(
        0xFF1A1B26, 0xFFC0CAF5, 0xFF7AA2F7, 0xFFBB9AF7, 0xFF7DCFFF,
        0xFFF7768E, 0xFF9ECE6A, 0xFFE0AF68,
        raised = 0xFF24283B, backgroundAlt = 0xFF16161E, subtle = 0xFFA9B1D6, muted = 0xFF565F89,
    )

    val TokyoNightStorm = dark(
        0xFF24283B, 0xFFC0CAF5, 0xFF7AA2F7, 0xFFBB9AF7, 0xFF7DCFFF,
        0xFFF7768E, 0xFF9ECE6A, 0xFFE0AF68,
        raised = 0xFF2F3549, backgroundAlt = 0xFF1F2335, subtle = 0xFFA9B1D6, muted = 0xFF565F89,
    )

    val TokyoNightMoon = dark(
        0xFF222436, 0xFFC8D3F5, 0xFF82AAFF, 0xFFC099FF, 0xFF86E1FC,
        0xFFFF757F, 0xFFC3E88D, 0xFFFFC777,
        raised = 0xFF2F334D, backgroundAlt = 0xFF1E2030, subtle = 0xFFA9B8E8, muted = 0xFF636DA6,
    )

    val GruvboxDarkHard = dark(
        0xFF1D2021, 0xFFEBDBB2, 0xFFFE8019, 0xFF8EC07C, 0xFFFABD2F,
        0xFFFB4934, 0xFFB8BB26, 0xFFFABD2F,
        raised = 0xFF32302F, backgroundAlt = 0xFF151617, subtle = 0xFFD5C4A1, muted = 0xFF928374,
    )

    val GruvboxDarkSoft = dark(
        0xFF32302F, 0xFFEBDBB2, 0xFFFE8019, 0xFF8EC07C, 0xFFFABD2F,
        0xFFFB4934, 0xFFB8BB26, 0xFFFABD2F,
        raised = 0xFF45403D, backgroundAlt = 0xFF272524, subtle = 0xFFD5C4A1, muted = 0xFF928374,
    )

    val KanagawaDragon = dark(
        0xFF181616, 0xFFC5C9C5, 0xFF8BA4B0, 0xFF957FB8, 0xFFC0A36E,
        0xFFC4746E, 0xFF8A9A7B, 0xFFC4B28A,
        raised = 0xFF282727, backgroundAlt = 0xFF12120F, subtle = 0xFFA6A69C, muted = 0xFF625E5A,
    )

    val RosePineMoon = dark(
        0xFF232136, 0xFFE0DEF4, 0xFFC4A7E7, 0xFFEA9A97, 0xFF9CCFD8,
        0xFFEB6F92, 0xFF9CCFD8, 0xFFF6C177,
        raised = 0xFF2A273F, backgroundAlt = 0xFF1D1B2E, subtle = 0xFF908CAA, muted = 0xFF6E6A86,
    )

    val SolarizedDark = dark(
        0xFF002B36, 0xFF93A1A1, 0xFF268BD2, 0xFF2AA198, 0xFFB58900,
        0xFFDC322F, 0xFF859900, 0xFFCB4B16,
        raised = 0xFF073642, backgroundAlt = 0xFF001E26, subtle = 0xFF839496, muted = 0xFF586E75,
    )

    val OneDark = dark(
        0xFF282C34, 0xFFABB2BF, 0xFF61AFEF, 0xFFC678DD, 0xFFE5C07B,
        0xFFE06C75, 0xFF98C379, 0xFFD19A66,
        raised = 0xFF3E4451, backgroundAlt = 0xFF21252B, subtle = 0xFF9DA5B4, muted = 0xFF5C6370,
    )

    val MonokaiPro = dark(
        0xFF2D2A2E, 0xFFFCFCFA, 0xFFFFD866, 0xFFFC9867, 0xFFA9DC76,
        0xFFFF6188, 0xFFA9DC76, 0xFFFFD866,
        raised = 0xFF403E41, backgroundAlt = 0xFF221F22, subtle = 0xFFC1C0C0, muted = 0xFF727072,
    )

    val MaterialOcean = dark(
        0xFF0F111A, 0xFFA6ACCD, 0xFF82AAFF, 0xFFC792EA, 0xFFC3E88D,
        0xFFF07178, 0xFFC3E88D, 0xFFFFCB6B,
        raised = 0xFF1A1C28, backgroundAlt = 0xFF0A0C12, subtle = 0xFF8F93A2, muted = 0xFF4B526D,
    )

    val OxocarbonDark = dark(
        0xFF161616, 0xFFF2F4F8, 0xFF3DDBD9, 0xFFBE95FF, 0xFFEE5396,
        0xFFFF6B8B, 0xFF42BE65, 0xFFFFB000,
        raised = 0xFF262626, backgroundAlt = 0xFF0F0F0F, subtle = 0xFFB6B8BA, muted = 0xFF525252,
    )

    val Poimandres = dark(
        0xFF1B1E28, 0xFFE4F0FB, 0xFF89DDFF, 0xFFA6ACCD, 0xFF5DE4C7,
        0xFFD0679D, 0xFF5DE4C7, 0xFFFFFAC2,
        raised = 0xFF252B3B, backgroundAlt = 0xFF151821, subtle = 0xFFA6ACCD, muted = 0xFF767C9D,
    )

    val Vesper = dark(
        0xFF101010, 0xFFFFFFFF, 0xFFFFC799, 0xFFA0A0A0, 0xFF99FFE4,
        0xFFFF8080, 0xFF99FFE4, 0xFFFFC799,
        raised = 0xFF1C1C1C, backgroundAlt = 0xFF0A0A0A, subtle = 0xFFB0B0B0, muted = 0xFF505050,
    )

    val Nightfox = dark(
        0xFF192330, 0xFFCDCECF, 0xFF719CD6, 0xFF9D79D6, 0xFF63CDCF,
        0xFFC94F6D, 0xFF81B29A, 0xFFDBC074,
        raised = 0xFF233247, backgroundAlt = 0xFF131A24, subtle = 0xFFAEB6C2, muted = 0xFF526477,
    )

    val Carbonfox = dark(
        0xFF161616, 0xFFF2F4F8, 0xFF78A9FF, 0xFFBE95FF, 0xFF33B1FF,
        0xFFEE5396, 0xFF25BE6A, 0xFFFFB000,
        raised = 0xFF262626, backgroundAlt = 0xFF0E0E0E, subtle = 0xFFB6B8BA, muted = 0xFF525252,
    )

    val Duskfox = dark(
        0xFF232136, 0xFFE0DEF4, 0xFFC4A7E7, 0xFFEA9A97, 0xFF9CCFD8,
        0xFFEB6F92, 0xFF9CCFD8, 0xFFF6C177,
        raised = 0xFF2D2A45, backgroundAlt = 0xFF1C1A2B, subtle = 0xFF908CAA, muted = 0xFF6E6A86,
    )

    val Terafox = dark(
        0xFF152528, 0xFFE6E6E6, 0xFF5CB8B2, 0xFFA1CDD8, 0xFFD4A27F,
        0xFFE85C51, 0xFF7AA4A1, 0xFFF2C14E,
        raised = 0xFF1F3538, backgroundAlt = 0xFF101C1E, subtle = 0xFFB6C4C6, muted = 0xFF5C6D6E,
    )

    val HorizonDark = dark(
        0xFF1C1E26, 0xFFD5D8DA, 0xFFF06AA8, 0xFFF09483, 0xFF26BBD9,
        0xFFE95678, 0xFF29D398, 0xFFFAB795,
        raised = 0xFF2E303E, backgroundAlt = 0xFF16171F, subtle = 0xFFB8BCC4, muted = 0xFF6C6F93,
    )

    val Sonokai = dark(
        0xFF2C2E34, 0xFFE2E2E3, 0xFFFC5D7C, 0xFF9ED072, 0xFFF39660,
        0xFFF75F5F, 0xFF9ED072, 0xFFE7C664,
        raised = 0xFF3B3E45, backgroundAlt = 0xFF23252A, subtle = 0xFFB8B9BC, muted = 0xFF7F8490,
    )

    val Palenight = dark(
        0xFF292D3E, 0xFFA6ACCD, 0xFF82AAFF, 0xFFC792EA, 0xFF89DDFF,
        0xFFFF5370, 0xFFC3E88D, 0xFFFFCB6B,
        raised = 0xFF32374D, backgroundAlt = 0xFF202331, subtle = 0xFF959DCB, muted = 0xFF676E95,
    )

    val Eldritch = dark(
        0xFF0D0B14, 0xFFD8D4E8, 0xFF37F499, 0xFFA48CF2, 0xFF04D1F9,
        0xFFF16A6A, 0xFF37F499, 0xFFF1DF6D,
        raised = 0xFF1A1726, backgroundAlt = 0xFF08070D, subtle = 0xFFB0AAC8, muted = 0xFF5A5470,
    )

    val Moonfly = dark(
        0xFF1C1E26, 0xFFC4C4C4, 0xFF80A0FF, 0xFFB58BD8, 0xFF7FDBCA,
        0xFFFF6C6B, 0xFF8CC85F, 0xFFEFB570,
        raised = 0xFF2A2D39, backgroundAlt = 0xFF161820, subtle = 0xFFA5A5A5, muted = 0xFF5C5F66,
    )

    val Zenburn = dark(
        0xFF3F3F3F, 0xFFDCDCCC, 0xFFF0DFAF, 0xFF8FB28F, 0xFF94BFF3,
        0xFFCC9393, 0xFF7F9F7F, 0xFFE0CF9F,
        raised = 0xFF4F4F4F, backgroundAlt = 0xFF353535, subtle = 0xFFC4C4B4, muted = 0xFF7F7F7F,
    )

    val Cobalt2 = dark(
        0xFF193549, 0xFFFFFFFF, 0xFFFFC600, 0xFF2AFFDF, 0xFF0088FF,
        0xFFFF628C, 0xFF3AD900, 0xFFFF9D00,
        raised = 0xFF234B67, backgroundAlt = 0xFF12283A, subtle = 0xFFCFD7E0, muted = 0xFF5A7A99,
    )

    val TomorrowNight = dark(
        0xFF1D1F21, 0xFFC5C8C6, 0xFF81A2BE, 0xFFB294BB, 0xFFF0C674,
        0xFFCC6666, 0xFFB5BD68, 0xFFDE935F,
        raised = 0xFF282A2E, backgroundAlt = 0xFF151719, subtle = 0xFFB4B7B4, muted = 0xFF5E6060,
    )

    val Jellybeans = dark(
        0xFF151515, 0xFFE8E8D3, 0xFF8197BF, 0xFF99AD6A, 0xFFCF6A4C,
        0xFFCF6A4C, 0xFF99AD6A, 0xFFFAD07A,
        raised = 0xFF262626, backgroundAlt = 0xFF101010, subtle = 0xFFC5C5B5, muted = 0xFF5F5F5F,
    )
}
