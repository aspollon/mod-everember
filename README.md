# mod-everember

Things that were never in the game, for a Conquest of Azeroth server (AzerothCore 3.3.5a).

**Veiled relics.** A slain creature sometimes leaves one. From that moment a language model writes what it was: from this
creature, this place, for your class. A few seconds later you can unveil it with a right-click.

**The Everember Reliquary.** Every character owns it: the button on the minimap, or `/reliquary`. Lay in two to four things,
anything but quest items, mounts and companions. Two are needed, so two places glow until something lies there. What you
wear or wield is taken off when you drag it in.

Order and place make no difference. If something to wear or to wield is among them, the finest of those pieces says what kind
of thing comes out: a staff and a piece of meat make a staff. If nothing of that sort went in, it becomes jewellery, a cloak,
something to hold, or a drink. The window says which before you press the button.

- *Gentle flame:* the same things always make the same thing, for everyone on the realm. A new recipe may turn to ash
  first (20 %) and work the next time; a known one never fails. It is written into your Book of
  Embers, sorted as a tree: Weapons, Daggers, the recipe, and below it every recipe that adds one more thing.
- *Blazing flame:* something better, something odd, or only ash. Each result is one of a kind. Everember Ash feeds the
  blaze and betters the odds; it is no ingredient.

When only ash is left, weapons, armour and jewellery come back unharmed; everything else is lost
(`Everember.Fail.KeepGear`).

What came out of the reliquary may go in again. In the Book of Embers such a recipe hangs below the thing it grew out of.
If mod-hearthcraft is there, the gentle flame makes the same of cooking ingredients as a cook who already knows the recipe.

The fire burns **embers**, 10 for a gentle and 30 for a blazing flame. Slain foes leave them, and they go straight into the
reliquary, up to 500. They are no item and cannot be traded. If nothing comes of an attempt because the model did not answer,
no ember is lost.

**Tidying up.** What a relic, a blazing flame or a core makes is made for one hero and never comes up for anybody else. When
its last copy is sold, thrown away or burnt, it can still be bought back for `Everember.Forget.Days` (14) days and is then
forgotten for good. What a recipe makes always stays. Game masters open `/reliquary gm` (or the key beside the reliquary):
every made thing, for whom and when it was made, how many copies there are, who wears or keeps them, and how many heroes have
the recipe. Administrators can mark things there and remove them, or remove everything unused at once.

**Everember Cores.** The rarest thing of all: once in a very long while a slain foe leaves one, bosses and rare creatures
more readily, and the end of a saga of mod-personal-journey always does. A core remembers where it came from. Lay it into the
reliquary with one to three other things: it never fails and always gives at least an epic item for your level that tells of
this memory. Epic things beside it may make it legendary.

The model decides freely what a thing is like: name, story, looks, stats, a curse, companions that walk and fight beside
you while you wear it, a creature's shape, any fair spell in the game, a change of size. The realm measures the strength.

## Needs

- mod-ollama-chat-coa with a language model. Without an answer nothing new is made and nothing is lost.
- The add-on in `client/AddOns` for the window and the book. AFK Realm hands it out.
- No core patch and no client patch: the server tells the client about each item as it is made.

## For game masters

| Command | |
|---|---|
| `.everember relic` | a veiled relic of the selected creature, to try it out |
| `.everember core` | an Everember Core, from the selected creature if there is one |
| `.everember embers <number>` | fills the fire of the selected character, or your own |
| `.everember find <letters>` | made items by name, the newest first |
| `.everember info <number or link>` | what an item is made of, and its recipe |
| `.everember delete <number or link>` | takes this item from everyone and forgets its recipe |
| `.everember reset confirm` | takes every made item, and with mod-hearthcraft every invented dish, from everyone and forgets all recipes |

Characters who are offline lose deleted items when they log in; mail, auctions and guild banks are cleaned at the next start.
Do not remove the module while people carry made items: the server deletes items it does not know.

## The weapon that grows

With [mod-personal-journey](https://github.com/aspollon/mod-personal-journey) a saga may turn on a single weapon: it comes
to the hero plain and worn, in the kind they fight with, and is forged anew at the end of every act - finer, fit for the
level they have by then - until it is epic and holds a power of its own. Its name stays from first to last.
