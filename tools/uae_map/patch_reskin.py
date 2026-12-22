"""UAE reskin, part 1: rename creatures/tiers in user-facing text to match the new art.
Usage: patch_reskin.py <app/src/main dir> [<extra ChronicleStory.kt copy>]. Atomic."""
import sys, os

base = sys.argv[1]
extra = sys.argv[2:]

def load(p):
    raw = open(p, newline='').read()
    return raw.replace('\r\n', '\n'), ('\r\n' in raw)

edits = {
    'cpp/GameLogic.cpp': [
        ('"Evolve a soldier to King Kong"', '"Evolve a soldier to Champion"', 1),
        ('"A giant ape has been sighted in the wilds -- send your strongest soldiers!"',
         '"A desert ghoul has been sighted in the dunes -- send your strongest soldiers!"', 1),
        ('"Word of your riches has drawn a giant ape out of the wilds!"',
         '"Word of your riches has drawn a desert ghoul out of the dunes!"', 1),
        ('"A wild elephant has been sighted -- it hits hard, send soldiers together."',
         '"A raging camel bull has been sighted -- it hits hard, send soldiers together."', 1),
        ('"A wild bear has been sighted -- it hits hard, send soldiers together."',
         '"A striped hyena has been sighted -- it bites hard, send soldiers together."', 1),
        ('"A Giant Ape is rampaging near your kingdom!"', '"A Desert Ghoul is rampaging near your kingdom!"', 1),
        ('"An Elephant is rampaging near your kingdom!"', '"A raging camel bull is loose near your kingdom!"', 1),
        ('"A Bear is prowling near your kingdom!"', '"A striped hyena is prowling near your kingdom!"', 1),
        ('"A veteran Cavalier has transformed into a mighty King Kong!"',
         '"A veteran Cavalier has risen to become a mighty Champion!"', 1),
        ('"VICTORY! The giant ape has been slain! "', '"VICTORY! The desert ghoul has been slain! "', 1),
        ('target->type == EntityType::ELEPHANT ? "Elephant" : "Bear",',
         'target->type == EntityType::ELEPHANT ? "Camel bull" : "Striped hyena",', 1),
        ('"The giant ape crushed %s and withdrew back into the wilds."',
         '"The desert ghoul crushed %s and withdrew back into the dunes."', 1),
        ('"The giant ape is on the attack -- send soldiers to fight it off!"',
         '"The desert ghoul is on the attack -- send soldiers to fight it off!"', 1),
        ('"The giant ape smashed your already-damaged %s to rubble and made "',
         '"The desert ghoul smashed your already-damaged %s to rubble and made "', 1),
        ('"The giant ape rampaged through your %s and made off with much of "',
         '"The desert ghoul rampaged through your %s and made off with much of "', 1),
        ('"The giant ape is on the move and closing in -- keep watch!"',
         '"The desert ghoul is on the move and closing in -- keep watch!"', 1),
        ('const char *name = isBear ? "bear" : "elephant";',
         'const char *name = isBear ? "striped hyena" : "raging camel bull"; // 2026-11-28 UAE reskin', 1),
    ],
    'java/com/koh/myapplication/ChronicleStory.kt': [
        ('"Evolve a soldier all the way to the King Kong tier."', '"Evolve a soldier all the way to the Champion tier."', 1),
        ('"Defeat the Giant Ape."', '"Defeat the Desert Ghoul."', 1),
        ('"Defeat an elephant and a bear."', '"Defeat a raging camel bull and a striped hyena."', 1),
        ('"Have 5 soldiers at the King Kong tier."', '"Have 5 soldiers at the Champion tier."', 1),
        ('old stories return: a great beast that roams the dunes and raids the gardens. It must be stopped once and for all.',
         'old stories return: a desert ghoul, the creature of Arabian folklore, roams the dunes and raids the gardens. It must be stopped once and for all.', 1),
        ('Your soldiers prove themselves against the two mightiest beasts of the land.',
         'Your soldiers prove themselves against a raging camel bull and a striped hyena, the fiercest animals of the desert.', 1),
    ],
}

targets = {os.path.join(base, k): v for k, v in edits.items()}
for e in extra:
    targets[e] = edits['java/com/koh/myapplication/ChronicleStory.kt']

out = {}
for path, reps in targets.items():
    text, crlf = load(path)
    for old, new, n in reps:
        if text.count(old) != n:
            raise SystemExit(f'{path}: expected {n} of {old[:70]!r}, found {text.count(old)}')
        text = text.replace(old, new)
    out[path] = (text, crlf)
for path, (text, crlf) in out.items():
    open(path, 'w', newline='').write(text.replace('\n', '\r\n') if crlf else text)
print('reskin text patch OK:', len(out), 'files')
