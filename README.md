# SkillsUnleashed

A new fourth ability for every specialization. Learn it in the skill tree and use it with key 4.

## Features

| Class and specialization | Ability | What it does |
|---|---|---|
| Warrior, Berserker | Uppercut | You hop forward and launch an enemy into the air; its landing stuns everyone around it. |
| Warrior, Guardian | Taunt | Your shout makes the aimed enemy come for you, and its hits on you are weaker. |
| Ranger, Sniper | Bow of Light | You summon a bow for one charged shot whose arrow pierces every enemy. |
| Ranger, Scout | Trap Deployment | You toss a bear trap that hurts and snares the first enemy on it, up to 3 at once. |
| Rogue, Assassin | Shadow Strike | Four shadows of you dash through the aimed spot and strike hard. |
| Rogue, Ninja | Flash Bomb | You backflip, throw a smoke bomb that hurts and stuns, and vanish from every enemy. |
| Mage, Fire Mage | Fire Circle | Hold to charge your mana, then release a burning circle where you aim. |
| Mage, Water Mage | Chain of the Deep | A water pulse binds every enemy it reaches in place. |

## Options

| Option | Default | What it does |
|---|---|---|
| `log_effects` | `false` | Writes a log line for each effect and sound an ability starts (for testing) |

Set it in the console with `config skills_unleashed log_effects true`.

## Multiplayer

Client + Server

## Requirements

- [Kyubu](https://github.com/kyubumods/kyubu) 1.1.0 or newer
- EMTweaks (required)

## Getting it

Players install it in the game: choose **Mods** on the title menu (ModManager, which the Kyubu installer adds)
and pick it from the catalog.

## Building

The mod is Lua only: the folder `skills_unleashed/` is the mod, ready to copy into the game's `mods/`. Its
`scripts/` are bundled from `src/`; after editing `src/`, run from the Kyubu checkout
`python tools/bundle_lua.py --mod <this folder>/skills_unleashed`.

The unit tests build against a checkout of the Kyubu repository and need an EMTweaks checkout beside this
one (or `-DEMTWEAKS_DIR=<folder>`):

```bash
cmake -S <kyubu checkout> -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKYUBU_BUILD_TESTS=ON -DKYUBU_MODS=<this folder>
cmake --build build --target skills_unleashed_tests && ctest --test-dir build -R skills_unleashed
```

## Licence

MIT, in [LICENSE](LICENSE).
