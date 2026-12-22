package com.koh.myapplication

/**
 * 2026-11-28: the UAE story ("Chronicle") -- one chapter per level, from the
 * founding of the Abu Dhabi settlement (1761) to the Union (1971).
 *
 * The player leads a fictional family, "the House of <name>", across the
 * generations; real rulers are mentioned only as history, never played.
 * Historical notes were checked against published sources (Qasr Al Hosn 1761;
 * Ghous Al Kabir June-September; pearling's collapse in the late 1920s-1930s;
 * first Abu Dhabi crude shipped 1962; the July 18, 1971 meeting in Dubai; the
 * Union on December 2, 1971; Ras Al Khaimah joining on February 10, 1972).
 *
 * Index = GameLogic::getGoalStage() (0-based). Entry 25 is the epilogue shown
 * once all 25 levels are done. Each `task` must match the level's real
 * condition in GameLogic::getGoalProgress()/getGoalTarget() -- update both
 * together. "{name}" is replaced with the player's chosen name.
 */
object ChronicleStory {

    data class Part(val number: Int, val title: String, val era: String)

    data class Chapter(
        val part: Int,
        val year: String,
        val title: String,
        val story: String,
        val task: String,
        val heritage: String
    )

    val parts = listOf(
        Part(1, "The Island Settlement", "1761 – 1790s"),
        Part(2, "The Pearl Coast", "1790s – 1850s"),
        Part(3, "Desert Alliances", "1850s – 1900s"),
        Part(4, "The Trucial Coast", "1900s – 1950s"),
        Part(5, "Toward the Union", "1950s – 1971")
    )

    val chapters = listOf(
        // ---- Part 1: The Island Settlement ----------------------------------
        Chapter(1, "1761", "A Well in the Sand",
            "Hunters of the Bani Yas, the story goes, followed a gazelle across the shallows from the Liwa desert and found sweet water on a low island. They called it Abu Dhabi, the father of the gazelle. The House of {name} is among the families who come to settle beside the well.",
            "Gather 200 wood from date palms, ghaf trees and mangroves.",
            "Around 1761 a watchtower was raised to guard the island's only freshwater well. It still stands at the heart of Qasr Al Hosn."),
        Chapter(1, "1760s", "Houses of Palm",
            "Wood is cut and fronds are stripped and woven. On the island the first homes rise as barasti: walls and roofs of palm fronds that let the sea breeze pass through.",
            "Build a House.",
            "Barasti homes were cool and quick to build. Families with means later built in coral stone and gypsum."),
        Chapter(1, "1770s", "Treasure of the Shallows",
            "The waters around the island hide oyster beds. Your people wade out at low tide and bring back the first pearls, worth more than any catch of fish.",
            "Gather 100 gold from the pearl beds along the coast.",
            "Pearls from these waters were traded for centuries, as far as India, Asia and Europe."),
        Chapter(1, "1770s", "Gardens of Date Palms",
            "A settlement cannot live on pearls alone. The House of {name} plants a garden by the water, so there will be food when the boats are away.",
            "Build a Farm, then tap it to plant a crop.",
            "Many families pearled in the summer and tended their date gardens in the winter."),
        Chapter(1, "1780s", "Stores for the Summer",
            "Summer is long and fierce. Full storehouses mean no one goes hungry while the men are at sea and the caravans are slow.",
            "Gather 300 food.",
            "Dried dates kept for months and fed crews and caravans through the hottest season."),

        // ---- Part 2: The Pearl Coast ------------------------------------------
        Chapter(2, "1790s", "Guardians of the Shore",
            "The settlement is growing, and its pearls and stores have not gone unnoticed. The House of {name} gathers its first guards to watch the shore and the well.",
            "Have 3 soldiers.",
            "By the 1790s the watchtower had grown into a fort, and the ruling family moved its seat from Liwa to the island."),
        Chapter(2, "1800s", "First Blood on the Sand",
            "Wolves stalk the herds and raiders camp in the dunes. Your guards ride out to meet them before they reach the houses.",
            "Defeat 5 enemies (wolves, raiders or camps).",
            "Watchtowers dotted the coast and the oases, so a warning could pass from one to the next."),
        Chapter(2, "1820s", "Safe Waters",
            "Word spreads that the island is defended. Pearling boats can leave and return without fear, and traders begin to call more often.",
            "Reach 10 victories.",
            "In 1853 the sheikhdoms of this coast signed a Perpetual Maritime Truce with Britain, and the coast became known as the Trucial Coast."),
        Chapter(2, "1830s", "The Pearling Crews",
            "A pearling boat needs many hands: divers who go down with a stone weight and a nose clip, pullers who haul them up, and a captain, the nakhuda, who knows the beds. Your household must grow.",
            "Have 8 villagers.",
            "The Great Dive, Ghous Al Kabir, ran from June to September. Crews were at sea for months at a time."),
        Chapter(2, "1840s", "Drills at Dawn",
            "Numbers alone do not win fights. Before the heat of the day, your guards practise with sword and bow until every move is sure.",
            "Upgrade 3 soldiers to level 2 or higher.",
            "Training and skill mattered more than numbers for small coastal garrisons."),

        // ---- Part 3: Desert Alliances -----------------------------------------
        Chapter(3, "1850s", "A Season of Fortune",
            "A rich pearling season fills the chests of the House of {name}. Merchants arrive from across the sea, and a wise house keeps a reserve for the lean years.",
            "Hold 500 gold at once.",
            "Merchants often lent money to the nakhudas before each season and were repaid in pearls."),
        Chapter(3, "1860s", "The Fort Rises",
            "Coral stone is cut, walls are raised and the old tower is joined by new ones. The fort becomes the place where decisions are made and guests are received.",
            "Upgrade the Palace to level 3.",
            "Through the 19th century Qasr Al Hosn grew from a single tower into the seat of government."),
        Chapter(3, "1870s", "Caravans to Liwa and Al Ain",
            "Camel caravans link the coast to the date oases of Liwa and the springs of Al Ain. Keeping those routes safe brings trade, friendship and loyalty. Raiders hold both oases for now -- open Emirates on this card to see them.",
            "Reach 50 victories.",
            "Al Ain's aflaj, channels that carry water from the mountains to the palm groves, have been used for thousands of years."),
        Chapter(3, "1880s", "Wisdom of the Majlis",
            "Every day people come to the majlis to settle disputes, ask for help and share news. A leader who listens is trusted by the whole desert.",
            "Earn 1,000 XP.",
            "The majlis, an open sitting room where anyone could speak to their leaders, is still part of Emirati life today."),
        Chapter(3, "1890s", "A Full Muster",
            "Allies from the oases send their young men. For the first time, the House of {name} can call a full company to arms.",
            "Command 20 soldiers.",
            "Alliances between tribes and families were the backbone of security in the desert."),

        // ---- Part 4: The Trucial Coast ----------------------------------------
        Chapter(4, "1900s", "New Skills, New Ranks",
            "Your company needs more than spears. Train archers, or let your best foot soldiers learn the bow.",
            "Have an Archer or better: hire one, or upgrade a Foot Soldier fully and then once more.",
            "Archery and horsemanship were prized skills, passed from one generation to the next."),
        Chapter(4, "1910s", "Veterans of the Coast",
            "Some of your soldiers have stood in many fights. Their names are known in every house, and the young ones follow their lead.",
            "Have 3 Veteran soldiers (5 victories each).",
            "Experienced fighters taught the young, keeping hard-won knowledge alive."),
        Chapter(4, "1920s", "A Champion of Legend",
            "Tales are told around the fire of a warrior without equal. Train one of your soldiers to become that legend.",
            "Evolve a soldier all the way to the Champion tier.",
            "Stories, poems and songs kept the memory of brave deeds alive across the desert."),
        Chapter(4, "1930s", "The Fort at Its Height",
            "The fort reaches its full size, its white walls and towers visible from far out at sea. It is the heart of the House of {name}.",
            "Upgrade the Palace to level 5.",
            "The outer walls of Qasr Al Hosn were added in the 20th century around the original fort."),
        Chapter(4, "1930s", "Pearls Lose Their Shine",
            "The world economy has crashed and cheap cultured pearls from Japan flood the markets. Hard years arrive on the coast. Your people decide to build something that will outlast the hard times.",
            "Build a Wind Tower: lay its foundations, then it is paid off in instalments as it rises.",
            "In the late 1920s and early 1930s, the Great Depression and cultured pearls brought the Gulf pearling industry to an end."),

        // ---- Part 5: Toward the Union -----------------------------------------
        Chapter(5, "1940s", "The Terror of the Dunes",
            "In the hard years, old stories return: a desert ghoul, the creature of Arabian folklore, roams the dunes and raids the gardens. It must be stopped once and for all.",
            "Defeat the Desert Ghoul.",
            "Oil company teams made the first geological surveys of this land in the early 1930s."),
        Chapter(5, "1950s", "Masters of the Wild",
            "Hunters must know the wild and respect it. Your soldiers prove themselves against a raging camel bull and a striped hyena, the fiercest animals of the desert.",
            "Defeat a raging camel bull and a striped hyena.",
            "Falconry, practised here for centuries, is recognised by UNESCO as part of humanity's living heritage."),
        Chapter(5, "1962", "Black Gold",
            "Oil found beneath the sea changes everything. In 1962 the first cargo of Abu Dhabi crude leaves Das Island, and new wealth reaches the coast.",
            "Have 2 Wind Towers standing.",
            "Abu Dhabi shipped its first crude oil cargo in 1962, the start of rapid growth across the country."),
        Chapter(5, "1968", "The Call for Unity",
            "Britain announces it will leave the Gulf. The rulers of the coast begin to talk of standing together as one. The House of {name} prepares its strongest company for the new age.",
            "Have 5 soldiers at the Champion tier.",
            "In 1968 Britain announced its withdrawal, and the rulers of the Trucial States began talks on a federation."),
        Chapter(5, "1971", "One Nation",
            "On July 18, 1971, the rulers of six emirates meet in Dubai and agree to unite. On December 2, 1971, the United Arab Emirates is proclaimed, with Sheikh Zayed bin Sultan Al Nahyan as its first President. The House of {name} stands among the families who answer the call.",
            "Unite all seven emirates: clear the raider camps guarding Dubai, Sharjah, Ajman, Umm Al Quwain, Ras Al Khaimah and Fujairah (open Emirates above).",
            "Ras Al Khaimah joined the federation on February 10, 1972. December 2 is celebrated every year as UAE National Day."),

        // ---- Epilogue (all 25 levels done) ------------------------------------
        Chapter(5, "Today", "The House of {name}",
            "From a well in the sand to a united nation, your family has seen it all: palm houses and pearl boats, caravans and forts, hard years and new beginnings. The story is complete, but the land is still yours to build.",
            "Every level is complete. Keep building, exploring and defending.",
            "From the Liwa sands to the Hajar mountains, the whole of the UAE is now open to explore.")
    )

    fun chapter(stage: Int): Chapter = chapters[stage.coerceIn(0, chapters.size - 1)]

    fun part(number: Int): Part = parts[(number - 1).coerceIn(0, parts.size - 1)]

    fun withName(text: String, name: String): String = text.replace("{name}", name)
}
