// mod-everember: things that were never in the game. Slain creatures sometimes leave a veiled relic, and every hero
// owns the Everember Reliquary, which melts two to four things into one. A language model (mod-ollama-chat-coa) invents
// the result freely: name, story, looks, stats, a curse, and wonders - a shape its wearer takes, companions that walk
// along, a spell, a change of size. It writes them in plain words ("wolf", "frost nova"); the realm finds the creature or
// spell that is meant and only measures how strong all this may be: quality, level, how many wonders fit.
//
// How an item can be new: its template is a copy of a real item (the donor) with a number of its own from
// FIRST_ENTRY on, kept in everember_item and served through the core's hook for runtime templates
// (LocalLevelScaling::ScaledItemTemplateOwner; the owner before us still gets everything else). The client learns the
// Item.dbc row from SMSG_PATCH_ITEM, the packet CoA uses for its own scaled items, so neither the exe nor a patch
// has to know these items beforehand. A number is never used twice: clients keep what they were told in their cache.
//
// Threads: loot and chat run inside map updates, the model answers on a worker. All of them only leave a note in
// g_inbox; items are made and given in the world update, when no map is running.

#include "Bag.h"
#include "Chat.h"
#include "CoaChatBridge.h"
#include "CraftLink.h"
#include "SagaWeapon.h"
#include "CommandScript.h"
#include "Config.h"
#include "AsyncCallbackProcessor.h"
#include "Creature.h"
#include "CreatureAI.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "GameTime.h"
#include "Group.h"
#include "Item.h"
#include "LocalLevelScaling.h"
#include "Log.h"
#include "LootMgr.h"
#include "Map.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "QueryCallback.h"
#include "Opcodes.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "TemporarySummon.h"
#include "UnitScript.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#if __has_include("AscensionAccountProgress.h")
#include "AscensionAccountProgress.h"
#endif

#include <algorithm>
#include <cmath>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
    uint32 constexpr FIRST_ENTRY = 4950000, LAST_ENTRY = 4999999;   // above CoA's own scaled items
    uint32 constexpr RELIC = 9907000, ASH = 9907001, CORE = 9907002;
    uint32 constexpr LAST_CLASSIC = 60000;     // donors and looks: items every client has
    uint16 constexpr SMSG_PATCH_ITEM_ROW = 0x0932;
    uint32 constexpr MAX_IN = 4, MAX_ASH = 10;

    struct Cfg
    {
        bool on = true, relics = true, reliquary = true;
        float normal = 0.7f, elite = 2.5f, rare = 15.0f, boss = 25.0f;
        uint32 magic[8] = { 0, 0, 15, 45, 80, 100, 0, 0 };   // chance that a relic of a quality holds magic at all
        uint32 melted[8] = { 0, 0, 35, 65, 90, 100, 0, 0 };  // the same for what comes out of the reliquary
        uint32 heirloom = 1, companions = 4;
        // the fire: what a flame burns, how much fits, what a hero begins with, and what the dead leave of it
        uint32 gentle = 10, blazing = 30, most = 500, begin = 50, failGentle = 20, failBlazing = 35, keepGear = 2, emberElite = 2, emberRare = 5, emberBoss = 10, emberDungeonBoss = 5;
        float emberDungeon = 10.0f;
        float ember = 17.0f;
        float coreNormal = 0.01f, coreElite = 0.1f, coreRare = 1.0f, coreBoss = 2.0f;   // chance that the dead leave a core
        bool coreSaga = true;      // and one at the end of every saga of mod-personal-journey
        uint32 waitSeconds = 90, perMinute = 6;
        uint32 forget = 14;        // days until a find nobody has any more is forgotten; 0 never
        std::string tone = "a dry, dark sense of humour now and then";
    } g;

    // ---- the made items ---------------------------------------------------------------------------------------

    struct Made
    {
        uint32 entry = 0, donor = 0, look = 0, quality = 0;
        uint32 shape = 0, pal = 0, pals = 0;   // worn: a display to take, a creature that walks along and how many
        float size = 1.0f;
        std::string stats;                     // "4,7,32" and "|5" for a curse; empty: the donor's own
        float boost = 1.0f;
        uint32 sell = 0, charges = 0;
        int32 spell = 0;
        uint32 trigger = 0, cooldown = 0;
        float ppm = 0;
        std::string name, flavor;
        uint32 origin = 0, born = 0, lost = 0; // 1 a relic, 2 the reliquary; when; since when nobody has one
        std::string hero;                      // for whom it was made
        bool dead = false;     // taken back by a game master: gone from the bags; the row goes at the next start, its number is never given twice
        std::unique_ptr<ItemTemplate> proto;
    };

    std::shared_mutex g_madeLock;
    std::unordered_map<uint32, Made> g_made;
    uint32 g_next = FIRST_ENTRY;
    bool g_snapshots = false;              // the core remembers sold and deleted things exactly
    LocalLevelScaling::ScaledItemTemplateResolver g_before = nullptr;

    bool Ours(uint32 entry) { return entry >= FIRST_ENTRY && entry <= LAST_ENTRY; }

    // what one point of a stat is worth
    float Worth(uint32 type)
    {
        return type == ITEM_MOD_ATTACK_POWER ? 0.5f : type == ITEM_MOD_SPELL_POWER ? 0.85f : type == ITEM_MOD_MANA_REGENERATION ? 2.0f : 1.0f;
    }

    // A power that stacks has to come again before it has run out, or it never holds more than one: twice in its duration
    // (a new application renews it). 0: does not stack, or is too short to build on. Asked for each time, so the things
    // made before keep up too.
    uint32 StackPace(int32 spell)
    {
        SpellInfo const* s = spell > 0 ? sSpellMgr->GetSpellInfo(uint32(spell)) : nullptr;
        if (!s || s->StackAmount < 2 || s->GetMaxDuration() < 10 * IN_MILLISECONDS)
            return 0;
        return uint32(s->GetMaxDuration()) / 2;
    }

    // The donor says how much, the model said what: its points go into the stats that were asked for. A curse takes from
    // one stat and pays for the others.
    void Restat(ItemTemplate& t, Made const& m)
    {
        float points = 0;
        for (uint32 i = 0; i < t.StatsCount && i < MAX_ITEM_PROTO_STATS; ++i)
            points += std::max(0.0f, float(t.ItemStat[i].ItemStatValue) * Worth(t.ItemStat[i].ItemStatType));
        if (points < 1.0f)
            points = t.Quality >= ITEM_QUALITY_UNCOMMON ? 1.0f + t.ItemLevel * 0.3f : 0.0f;
        points *= m.boost;
        size_t const bar = m.stats.find('|');
        std::vector<uint32> want;
        std::istringstream in(m.stats.substr(0, bar));
        for (std::string x; std::getline(in, x, ',');)
            if (!x.empty() && want.size() < 3)
                want.push_back(uint32(std::strtoul(x.c_str(), nullptr, 10)));
        uint32 const curse = bar == std::string::npos ? 0 : uint32(std::strtoul(m.stats.c_str() + bar + 1, nullptr, 10));
        static float const share[3][3] = { { 1, 0, 0 }, { 0.6f, 0.4f, 0 }, { 0.5f, 0.3f, 0.2f } };
        for (auto& st : t.ItemStat) { st.ItemStatType = 0; st.ItemStatValue = 0; }
        uint32 n = 0;
        for (; n < want.size(); ++n)
        {
            t.ItemStat[n].ItemStatType = want[n];
            t.ItemStat[n].ItemStatValue = std::max<int32>(1, int32(std::lround(points * (curse ? 1.2f : 1.0f) * share[want.size() - 1][n] / Worth(want[n]))));
        }
        if (curse)
        {
            t.ItemStat[n].ItemStatType = curse;
            t.ItemStat[n++].ItemStatValue = -std::max<int32>(1, int32(points * 0.25f / Worth(curse)));
        }
        t.StatsCount = n;
        float const body = 1.0f + (m.boost - 1.0f) * 0.4f;
        t.Armor = uint32(t.Armor * body);
        t.Block = uint32(t.Block * body);
        for (auto& d : t.Damage) { d.DamageMin *= body; d.DamageMax *= body; }
    }

    // Some looks have no icon at all: the game would show a question mark.
    bool HasIcon(uint32 display)
    {
        ItemDisplayInfoEntry const* x = display ? sItemDisplayInfoStore.LookupEntry(display) : nullptr;
        return x && x->inventoryIcon && *x->inventoryIcon;
    }

    std::unique_ptr<ItemTemplate> Build(Made const& m)
    {
        ItemTemplate const* donor = sObjectMgr->GetItemTemplate(m.donor);
        ItemTemplate const* look = sObjectMgr->GetItemTemplate(m.look);
        if (!donor)
            return nullptr;
        auto t = std::make_unique<ItemTemplate>(*donor);
        t->ItemId = m.entry;
        t->Name1 = m.name;
        t->Description = m.flavor;
        t->Quality = m.quality;
        if (look && (HasIcon(look->DisplayInfoID) || !HasIcon(t->DisplayInfoID)))
        {
            t->DisplayInfoID = look->DisplayInfoID;
            t->Material = look->Material;
            t->Sheath = look->Sheath;
        }
        // nothing that ties the copy to the donor's own story
        t->ItemSet = 0; t->StartQuest = 0; t->PageText = 0; t->MaxCount = 0; t->RandomProperty = 0; t->RandomSuffix = 0;
        t->RequiredReputationFaction = 0; t->RequiredReputationRank = 0; t->RequiredHonorRank = 0; t->RequiredCityRank = 0;
        t->RequiredSpell = 0; t->Area = 0; t->Map = 0; t->Duration = 0; t->HolidayId = 0; t->ItemLimitCategory = 0;
        t->LockID = 0; t->ScriptId = 0; t->DisenchantID = 0; t->BuyPrice = 0; t->SellPrice = m.sell;
        t->AllowableClass = uint32(-1); t->AllowableRace = uint32(-1);
        t->Flags = ItemFlags(t->Flags & ~(ITEM_FLAG_HAS_LOOT | ITEM_FLAG_UNIQUE_EQUIPPABLE));
        if (t->InventoryType)
        {
            t->Bonding = BIND_WHEN_EQUIPPED;
            t->Stackable = 1;
        }
        if (!m.stats.empty() && !t->ScalingStatDistribution && t->InventoryType)
            Restat(*t, m);
        else if (m.boost != 1.0f && !t->ScalingStatDistribution)
        {
            uint32 have = 0;
            for (uint32 i = 0; i < t->StatsCount && i < MAX_ITEM_PROTO_STATS; ++i)
                if (int32& v = t->ItemStat[i].ItemStatValue)
                {
                    // each stat leans a little its own way, always the same for the same item
                    float const lean = 0.88f + 0.06f * float((m.entry * 7 + i * 13) % 5);
                    int32 const now = int32(std::lround(v * m.boost * lean));
                    v = v > 0 ? std::max(1, now) : now;
                    ++have;
                }
            float const body = 1.0f + (m.boost - 1.0f) * 0.4f;
            t->Armor = uint32(t->Armor * body);
            t->Block = uint32(t->Block * body);
            for (auto& d : t->Damage) { d.DamageMin *= body; d.DamageMax *= body; }
            if (!have && t->InventoryType && t->Quality >= ITEM_QUALITY_UNCOMMON)
            {
                int32 const v = std::max<int32>(1, int32(t->ItemLevel * 0.18f * m.boost));
                t->StatsCount = 1;
                t->ItemStat[0].ItemStatType = ITEM_MOD_STAMINA;
                t->ItemStat[0].ItemStatValue = v;
            }
        }
        if (m.spell)
        {
            uint32 const pace = m.trigger == ITEM_SPELLTRIGGER_ON_USE || m.ppm > 0 ? StackPace(m.spell) : 0;
            // the power goes into the first free place; a donor's own powers stay (its stats often are such spells)
            for (auto& s : t->Spells)
                if (s.SpellId <= 0)
                {
                    s.SpellId = m.spell;
                    s.SpellTrigger = m.trigger;
                    s.SpellCharges = 0;
                    s.SpellPPMRate = pace ? std::min(6.0f, 60.0f * IN_MILLISECONDS / pace) : m.ppm;
                    s.SpellCooldown = m.trigger == ITEM_SPELLTRIGGER_ON_USE ? int32(pace ? pace : m.cooldown) : -1;
                    s.SpellCategory = 0;
                    s.SpellCategoryCooldown = -1;
                    break;
                }
        }
        return t;
    }

    ItemTemplate const* MadeTemplate(uint32 entry)
    {
        if (!Ours(entry))
            return nullptr;
        {
            std::shared_lock lock(g_madeLock);
            auto it = g_made.find(entry);
            if (it == g_made.end())
                return nullptr;
            if (it->second.proto)
                return it->second.proto.get();
        }
        // built when first asked for: this list is loaded before the realm's own item templates are
        std::unique_lock lock(g_madeLock);
        auto it = g_made.find(entry);
        if (it == g_made.end())
            return nullptr;
        if (!it->second.proto)
            it->second.proto = Build(it->second);
        return it->second.proto.get();
    }

    ItemTemplate const* Resolve(uint32 entry)
    {
        if (Ours(entry))
            return MadeTemplate(entry);
        return g_before ? g_before(entry) : nullptr;
    }

    // ---- small helpers ----------------------------------------------------------------------------------------

    std::mt19937 g_rng{ std::random_device{}() };
    uint32 Rand(uint32 a, uint32 b) { return a >= b ? a : std::uniform_int_distribution<uint32>(a, b)(g_rng); }   // world thread
    bool Roll(float percent) { return std::uniform_real_distribution<float>(0.0f, 100.0f)(g_rng) < percent; }
    template <class T> T const& Pick(std::vector<T> const& v) { return v[Rand(0, uint32(v.size()) - 1)]; }

    bool Real(Player* p) { return p && p->GetSession() && !p->GetSession()->IsBot(); }

    void Send(Player* p, std::string const& body)
    {
        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_WHISPER, LANG_ADDON, p, p, "EVR\t" + body);
        p->SendDirectMessage(&data);
    }

    void Say(Player* p, std::string const& text) { ChatHandler(p->GetSession()).SendSysMessage("|cffff9a3cEverember:|r " + text); }

    void SendRow(Player* p, ItemTemplate const* t)
    {
        WorldPacket data(SMSG_PATCH_ITEM_ROW, 8 * 4);
        data << uint32(t->ItemId) << uint32(t->Class) << uint32(t->SubClass) << uint32(t->SoundOverrideSubclass)
             << uint32(t->Material) << uint32(t->DisplayInfoID) << uint32(t->InventoryType) << uint32(t->Sheath);
        p->SendDirectMessage(&data);
    }

    bool NeedsRow(uint32 entry) { return Ours(entry) || entry == RELIC || entry == ASH || entry == CORE; }

    std::string JsonField(std::string const& text, char const* key)
    {
        size_t at = text.find(std::string("\"") + key + "\"");
        if (at == std::string::npos || (at = text.find(':', at)) == std::string::npos)
            return "";
        at = text.find_first_not_of(" \t\r\n", at + 1);
        if (at == std::string::npos)
            return "";
        std::string out;
        if (text[at] != '"')
        {
            while (at < text.size() && text[at] != ',' && text[at] != '}' && text[at] != '\n' && text[at] != ' ')
                out += text[at++];
            return out;
        }
        for (++at; at < text.size() && text[at] != '"'; ++at)
        {
            if (text[at] != '\\' || at + 1 >= text.size()) { out += text[at]; continue; }
            char const c = text[++at];
            if (c == 'n' || c == 'r' || c == 't') out += ' ';
            else if (c == 'u' && at + 4 < text.size())
            {
                uint32 const u = uint32(std::strtoul(text.substr(at + 1, 4).c_str(), nullptr, 16));
                out += u == 0x2019 || u == 0x2018 ? "'" : u == 0x2014 || u == 0x2013 ? "-" : u < 128 ? std::string(1, char(u)) : "";
                at += 4;
            }
            else out += c;
        }
        return out;
    }

    // what the model wrote, fit for a tooltip: one line, no colour codes, no quotes around it
    std::string Clean(std::string s, size_t most)
    {
        std::string out;
        for (char c : s)
            if (c != '|' && c != '"' && c != '\\' && c != '*' && c != '#' && uint8(c) >= 32)
                out += c;
        while (!out.empty() && (out.front() == ' ' || out.front() == '\'')) out.erase(out.begin());
        while (!out.empty() && out.back() == ' ') out.pop_back();
        if (out.size() > most)
        {
            size_t cut = out.rfind(most > 80 ? '.' : ' ', most - 1);
            out.resize(cut == std::string::npos || cut < most / 3 ? most : cut + (most > 80 ? 1 : 0));
            while (!out.empty() && (uint8(out.back()) & 0xC0) == 0x80) out.pop_back();
        }
        return out;
    }

    std::string Sql(std::string s) { CharacterDatabase.EscapeString(s); return s; }

    // ---- what there is to choose from (built once at startup, read only afterwards) ------------------------------

    using SlotKey = uint32;   // class, subclass, inventory type
    SlotKey KeyOf(ItemTemplate const* t)
    {
        uint32 const inv = t->InventoryType == INVTYPE_ROBE ? uint32(INVTYPE_CHEST) : t->InventoryType;
        return t->Class << 16 | t->SubClass << 8 | inv;
    }

    std::unordered_map<SlotKey, std::vector<ItemTemplate const*>> g_gear;
    std::vector<ItemTemplate const*> g_potions, g_heirlooms;
    struct Named { std::vector<std::string> words; std::string low; uint32 id = 0, level = 0; };
    std::vector<Named> g_spells, g_creatures;   // everything the model may call by name

    bool Presentable(ItemTemplate const* t)
    {
        if (t->ItemId > LAST_CLASSIC || !HasIcon(t->DisplayInfoID) || t->Name1.size() < 4)
            return false;
        for (char const* bad : { "Test", "TEST", "test ", "Monster", "Deprecated", "DEPRECATED", "OLD", "PH]", "[PH", "Unused", "UNUSED",
                                 "QA", "DEBUG", "NPC Equip", "(old", "2200", "90 Epic", "90 Green", "63 Blue", "Conjured", "zz", "DND" })
            if (t->Name1.find(bad) != std::string::npos)
                return false;
        return true;
    }

    bool WearableSlot(uint32 inv)
    {
        switch (inv)
        {
            case INVTYPE_NON_EQUIP: case INVTYPE_BODY: case INVTYPE_TABARD: case INVTYPE_BAG: case INVTYPE_AMMO:
            case INVTYPE_QUIVER: case INVTYPE_THROWN: return false;
            default: return true;
        }
    }

    // How much a spell can hurt or do is what the level allows, and nothing that ends a fight, moves the hero to another
    // place or makes things. `mine`: the hero casts it from an item.
    bool Safe(SpellInfo const* s, uint32 level)
    {
        if (!s || s->IsPassive() || s->HasAttribute(SPELL_ATTR0_DO_NOT_DISPLAY) || s->CasterAuraState || s->TargetAuraState || s->Stances ||
            s->CalcCastTime() > 3500 || s->GetMaxDuration() < 0 || s->GetMaxDuration() > 120 * IN_MILLISECONDS || s->IsChanneled())
            return false;
        for (int32 reagent : s->Reagent)
            if (reagent > 0)
                return false;
        bool any = false;
        for (SpellEffectInfo const& e : s->Effects)
        {
            if (!e.Effect)
                continue;
            int32 const most = std::abs(e.BasePoints) + std::abs(e.DieSides);
            switch (e.Effect)
            {
                case SPELL_EFFECT_SCHOOL_DAMAGE: case SPELL_EFFECT_HEAL: case SPELL_EFFECT_HEALTH_LEECH:
                    if (most > int32(20 + level * 11))
                        return false;
                    break;
                case SPELL_EFFECT_KNOCK_BACK: break;
                case SPELL_EFFECT_APPLY_AURA:
                    switch (e.ApplyAuraName)
                    {
                        case SPELL_AURA_PERIODIC_DAMAGE: case SPELL_AURA_PERIODIC_HEAL: case SPELL_AURA_PERIODIC_LEECH:
                            if (most > int32(6 + level * 4))
                                return false;
                            break;
                        case SPELL_AURA_SCHOOL_ABSORB:
                            if (most > int32(30 + level * 14))
                                return false;
                            break;
                        case SPELL_AURA_MOD_STUN: case SPELL_AURA_MOD_FEAR: case SPELL_AURA_MOD_CONFUSE:
                            if (s->GetMaxDuration() > 6 * IN_MILLISECONDS)
                                return false;
                            break;
                        case SPELL_AURA_MOD_ROOT: case SPELL_AURA_MOD_DECREASE_SPEED: case SPELL_AURA_TRANSFORM: case SPELL_AURA_MOD_SCALE:
                        case SPELL_AURA_MOD_RESISTANCE: case SPELL_AURA_MOD_ATTACKSPEED: case SPELL_AURA_DAMAGE_SHIELD: case SPELL_AURA_DUMMY:
                            if (std::abs(e.BasePoints) > int32(100 + level * 30) && e.ApplyAuraName != SPELL_AURA_TRANSFORM)
                                return false;
                            break;
                        case SPELL_AURA_MOD_INCREASE_SPEED:
                            if (most > 70)
                                return false;
                            break;
                        default: return false;
                    }
                    if (e.ApplyAuraName == SPELL_AURA_DUMMY)
                        continue;   // tells nothing on its own
                    break;
                default: return false;
            }
            any = true;
        }
        return any;
    }

    std::string SpellTitle(SpellInfo const* s) { return s && s->SpellName[0] ? std::string(s->SpellName[0]) : std::string(); }

    std::string Lower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return s;
    }

    // the words that carry meaning, plurals cut: "the Timber Wolves" -> timber, wolf
    std::vector<std::string> Words(std::string const& text)
    {
        static std::set<std::string> const idle = { "a", "an", "the", "of", "and", "with", "spell", "small", "little", "young", "your", "one", "two", "three" };
        std::vector<std::string> out;
        std::string w;
        for (char c : Lower(text) + " ")
        {
            if (std::isalnum(uint8(c))) { w += c; continue; }
            if (w.size() > 4 && w.compare(w.size() - 3, 3, "ves") == 0) w = w.substr(0, w.size() - 3) + "f";
            else if (w.size() > 3 && w.back() == 's' && w[w.size() - 2] != 's') w.pop_back();
            if (!w.empty() && !idle.count(w)) out.push_back(w);
            w.clear();
        }
        return out;
    }

    // The entry whose name comes nearest to what was asked for. The last word (or the one before "of") counts most: it is
    // the thing itself.
    Named const* Nearest(std::vector<Named> const& all, std::string const& text, uint32 level, std::function<bool(Named const&)> const& ok)
    {
        std::vector<std::string> const want = Words(text);
        if (want.empty())
            return nullptr;
        std::string const low = Lower(text);
        // "Ghost of a Knight" is a ghost
        size_t const of = low.find(" of "), head = of == std::string::npos ? want.size() : std::max<size_t>(1, Words(low.substr(0, of)).size());
        Named const* best = nullptr;
        float top = 0;
        for (Named const& n : all)
        {
            float score = n.low == low ? 40.0f : 0.0f;
            for (size_t i = 0; i < want.size(); ++i)
                for (std::string const& h : n.words)
                    if (h == want[i]) { score += i + 1 == head ? 14.0f : 8.0f; break; }
                    else if (h.size() > 4 && want[i].size() > 4 && (h.find(want[i]) != std::string::npos || want[i].find(h) != std::string::npos)) { score += 5.0f; break; }
            if (score <= 0)
                continue;
            score -= float(n.words.size()) * 0.8f + std::min(6.0f, std::abs(float(n.level) - float(level)) * 0.12f);
            if (score > top && ok(n)) { top = score; best = &n; }
        }
        return top >= 3.0f ? best : nullptr;
    }

    SpellInfo const* FindSpell(std::string const& text, uint32 level)
    {
        Named const* n = Nearest(g_spells, text, level, [level](Named const& x) { return x.level <= level + 3 && Safe(sSpellMgr->GetSpellInfo(x.id), level); });
        return n ? sSpellMgr->GetSpellInfo(n->id) : nullptr;
    }

    CreatureTemplate const* FindCreature(std::string const& text, uint32 level)
    {
        Named const* n = Nearest(g_creatures, text, level, [](Named const&) { return true; });
        return n ? sObjectMgr->GetCreatureTemplate(n->id) : nullptr;
    }

    void Index()
    {
        for (auto const& [id, t] : *sObjectMgr->GetItemTemplateStore())
        {
            if (!Presentable(&t))
                continue;
            if ((t.Class == ITEM_CLASS_WEAPON || t.Class == ITEM_CLASS_ARMOR) && WearableSlot(t.InventoryType))
            {
                if (t.Quality == ITEM_QUALITY_HEIRLOOM)
                {
                    if (t.ScalingStatDistribution)
                        g_heirlooms.push_back(&t);
                }
                else if (!t.HolidayId && !t.RequiredSkill && !(t.Class == ITEM_CLASS_WEAPON && (t.SubClass == ITEM_SUBCLASS_WEAPON_FISHING_POLE || t.SubClass == ITEM_SUBCLASS_WEAPON_MISC ||
                         t.SubClass == ITEM_SUBCLASS_WEAPON_EXOTIC || t.SubClass == ITEM_SUBCLASS_WEAPON_EXOTIC2)))
                    g_gear[KeyOf(&t)].push_back(&t);
            }
            else if (t.Class == ITEM_CLASS_CONSUMABLE && t.Spells[0].SpellId > 0 && t.Quality >= ITEM_QUALITY_NORMAL && !t.RequiredSkill && !t.HolidayId && !t.Area && !t.Map &&
                     (t.SubClass == ITEM_SUBCLASS_POTION || t.SubClass == ITEM_SUBCLASS_ELIXIR || t.SubClass == ITEM_SUBCLASS_FLASK || t.SubClass == ITEM_SUBCLASS_SCROLL))
                g_potions.push_back(&t);
        }
        // every spell that would be fair from an item: what heroes learn, what creatures cast, what items already do
        std::unordered_set<uint32> seen;
        auto spell = [&seen](uint32 id)
        {
            SpellInfo const* s = id && id < 80000 && seen.insert(id).second ? sSpellMgr->GetSpellInfo(id) : nullptr;
            std::string const title = SpellTitle(s);
            if (title.size() < 3 || title.find("Test") != std::string::npos || !Safe(s, 80))
                return;
            g_spells.push_back({ Words(title), Lower(title), id, s->SpellLevel ? s->SpellLevel : s->BaseLevel });
        };
        for (uint32 i = 0; i < sSkillLineAbilityStore.GetNumRows(); ++i)
            if (SkillLineAbilityEntry const* a = sSkillLineAbilityStore.LookupEntry(i); a && a->ClassMask)
                spell(a->Spell);
        if (QueryResult r = WorldDatabase.Query("SELECT DISTINCT `action_param1` FROM `smart_scripts` WHERE `source_type` = 0 AND `action_type` = 11 AND `entryorguid` > 0"))
            do spell((*r)[0].Get<uint32>()); while (r->NextRow());
        if (QueryResult r = WorldDatabase.Query("SELECT DISTINCT `Spell` FROM `creature_template_spell`"))
            do spell((*r)[0].Get<uint32>()); while (r->NextRow());
        for (auto const& [id, t] : *sObjectMgr->GetItemTemplateStore())
            if (id <= LAST_CLASSIC && t.Quality >= ITEM_QUALITY_UNCOMMON)
                for (auto const& x : t.Spells)
                    if (x.SpellId > 0 && (x.SpellTrigger == ITEM_SPELLTRIGGER_ON_USE || x.SpellTrigger == ITEM_SPELLTRIGGER_CHANCE_ON_HIT))
                        spell(uint32(x.SpellId));

        for (auto const& [id, c] : *sObjectMgr->GetCreatureTemplates())
        {
            if (id > 40000 || c.Models.empty() || c.Name.size() < 3 || (c.flags_extra & CREATURE_FLAG_EXTRA_TRIGGER) || c.type == CREATURE_TYPE_TOTEM ||
                c.type == CREATURE_TYPE_NOT_SPECIFIED || c.type == CREATURE_TYPE_GAS_CLOUD || c.type == 0 || c.VehicleId)
                continue;
            bool bad = false;
            for (char const* no : { "Trigger", "Bunny", "DND", "[", "Invisible", "Test", "Dummy", "Stalker", "Visual", "Spawner", "Target", "Credit", "Controller", "(", "zzOLD", "Mount" })
                bad = bad || c.Name.find(no) != std::string::npos;
            if (!bad)
                g_creatures.push_back({ Words(c.Name), Lower(c.Name), id, c.minlevel });
        }

        size_t gear = 0;
        for (auto const& [k, v] : g_gear) gear += v.size();
        LOG_INFO("server.loading", ">> Everember: {} pieces of gear and {} drinks and scrolls to draw on, {} spells and {} creatures to call by name",
            gear, g_potions.size(), g_spells.size(), g_creatures.size());
    }

    // ---- what suits a hero ------------------------------------------------------------------------------------

    struct Hero { uint32 guid = 0, level = 1, stats = 7, armour = 1, classMask = 0; std::string name, cls; std::set<uint32> skills; bool heirlooms = false; };

    Hero HeroOf(Player* p)
    {
        Hero h;
        h.guid = p->GetGUID().GetCounter();
        h.name = p->GetName();
        h.level = p->GetLevel();
        h.classMask = p->getClassMask();
        h.armour = p->HasSkill(SKILL_PLATE_MAIL) ? ITEM_SUBCLASS_ARMOR_PLATE : p->HasSkill(SKILL_MAIL) ? ITEM_SUBCLASS_ARMOR_MAIL :
                   p->HasSkill(SKILL_LEATHER) ? ITEM_SUBCLASS_ARMOR_LEATHER : ITEM_SUBCLASS_ARMOR_CLOTH;
        // whatever the class (CoA has its own): the hero's strongest stats say what gear they want. 1 agility, 2 strength, 4 intellect
        float const a = p->GetStat(STAT_AGILITY), s = p->GetStat(STAT_STRENGTH), i = p->GetStat(STAT_INTELLECT), top = std::max({ a, s, i, 1.0f }) * 0.85f;
        h.stats = (a >= top ? 1 : 0) | (s >= top ? 2 : 0) | (i >= top ? 4 : 0);
        for (uint32 const skill : { SKILL_SWORDS, SKILL_AXES, SKILL_BOWS, SKILL_GUNS, SKILL_MACES, SKILL_2H_SWORDS, SKILL_STAVES, SKILL_2H_MACES, SKILL_2H_AXES,
                                    SKILL_DAGGERS, SKILL_CROSSBOWS, SKILL_WANDS, SKILL_POLEARMS, SKILL_FIST_WEAPONS, SKILL_SHIELD, SKILL_CLOTH, SKILL_LEATHER, SKILL_MAIL, SKILL_PLATE_MAIL })
            if (p->HasSkill(skill))
                h.skills.insert(skill);
        if (ChrClassesEntry const* c = sChrClassesStore.LookupEntry(p->getClass()))
            h.cls = c->name[0];
#if __has_include("AscensionAccountProgress.h")
        h.heirlooms = AscensionAccountProgress::HasLevelOrPrestige(p, 60);   // CoA lets them be worn only then
#else
        h.heirlooms = true;
#endif
        return h;
    }

    bool Suits(Hero const& h, ItemTemplate const* t)
    {
        if (uint32 const skill = const_cast<ItemTemplate*>(t)->GetSkill(); skill && !h.skills.count(skill))
            return false;
        if (t->Class == ITEM_CLASS_ARMOR && t->SubClass >= ITEM_SUBCLASS_ARMOR_CLOTH && t->SubClass <= ITEM_SUBCLASS_ARMOR_PLATE &&
            t->InventoryType != INVTYPE_CLOAK && t->SubClass != h.armour)
            return false;
        if (t->Class == ITEM_CLASS_ARMOR && t->InventoryType == INVTYPE_RELIC)
            return false;   // librams, idols: one class each, and their powers are its spells
        return true;
    }

    // a donor's stats must be the hero's kind
    bool StatsSuit(Hero const& h, ItemTemplate const* t)
    {
        uint32 has = 0;
        bool magic = false;
        for (uint32 i = 0; i < t->StatsCount && i < MAX_ITEM_PROTO_STATS; ++i)
            if (t->ItemStat[i].ItemStatValue > 0)
                switch (t->ItemStat[i].ItemStatType)
                {
                    case ITEM_MOD_AGILITY: has |= 1; break;
                    case ITEM_MOD_STRENGTH: has |= 2; break;
                    case ITEM_MOD_INTELLECT: has |= 4; break;
                    case ITEM_MOD_SPELL_POWER: case ITEM_MOD_MANA_REGENERATION: case ITEM_MOD_SPIRIT: magic = true; break;
                    default: break;
                }
        if (has & ~h.stats)
            return (has & h.stats) != 0 && !((has & 4) && !(h.stats & 4));
        return !magic || (h.stats & 4);
    }

    struct Draft
    {
        ItemTemplate const* donor = nullptr;
        uint32 quality = ITEM_QUALITY_UNCOMMON;
        float boost = 1.0f;
    };

    // Creatures out in the land do not hand out what raids do: the item level a hero may find.
    uint32 Highest(uint32 level)
    {
        return level < 60 ? level + 8 : level < 70 ? 78 + (level - 60) * 5 : level < 80 ? 128 + (level - 70) * 8 : 213;
    }

    // The donor nearest in level and quality; a lesser one is made up for by the boost.
    bool PickDonor(Draft& d, Hero const& h, SlotKey key, uint32 level, bool forHero)
    {
        auto it = g_gear.find(key);
        if (it == g_gear.end())
            return false;
        std::vector<ItemTemplate const*> best;
        int32 score = INT32_MIN;
        uint32 const want = std::min<uint32>(d.quality, ITEM_QUALITY_EPIC);
        for (ItemTemplate const* t : it->second)
        {
            uint32 const req = t->RequiredLevel ? t->RequiredLevel : (t->ItemLevel > 5 ? t->ItemLevel - 5 : 1);
            if (req > level || t->ItemLevel > Highest(level) || t->Quality > want || t->Quality < ITEM_QUALITY_NORMAL || (forHero && !StatsSuit(h, t)))
                continue;
            int32 const s = -int32((level - req) / 3) * 2 - int32(want - t->Quality) * 5 + (t->StatsCount ? 3 : 0);
            if (s > score) { score = s; best.clear(); }
            if (s == score) best.push_back(t);
        }
        if (best.empty())
            return false;
        d.donor = Pick(best);
        uint32 const req = d.donor->RequiredLevel ? d.donor->RequiredLevel : (d.donor->ItemLevel > 5 ? d.donor->ItemLevel - 5 : 1);
        static float const worth[] = { 0.7f, 0.85f, 1.0f, 1.18f, 1.4f, 1.62f };
        d.boost = worth[std::min<uint32>(d.quality, 5)] / worth[std::min<uint32>(d.donor->Quality, 5)] * std::min(1.8f, float(level + 6) / float(req + 6));
        if (d.boost == 1.0f)
            d.boost = 1.001f;   // so that the stats still lean their own way
        return true;
    }

    // Looks of one kind of thing, each shown once.
    void AddLooks(std::vector<ItemTemplate const*>& looks, SlotKey key, uint32 level, uint32 count)
    {
        auto it = g_gear.find(key);
        if (it == g_gear.end())
            return;
        std::vector<ItemTemplate const*> near;
        for (uint32 reach : { 8u, 20u, 100u, 400u })
        {
            near.clear();
            for (ItemTemplate const* t : it->second)
                if (t->Quality >= ITEM_QUALITY_NORMAL && t->ItemLevel <= level + 5 + reach && t->ItemLevel + reach >= level)
                    near.push_back(t);
            if (near.size() >= count)
                break;
        }
        std::shuffle(near.begin(), near.end(), g_rng);
        std::set<uint32> shown;
        for (ItemTemplate const* t : near)
            if (count && shown.insert(t->DisplayInfoID).second) { looks.push_back(t); --count; }
    }

    // What the dead of each kind may leave. Nobody finds a greatsword in a wolf.
    std::vector<SlotKey> SlotsOf(Hero const& h, uint32 type)
    {
        std::vector<SlotKey> out;
        for (auto const& [key, v] : g_gear)
        {
            uint32 const cls = key >> 16, sub = key >> 8 & 255, inv = key & 255;
            ItemTemplate const* t = v.front();
            if (v.size() < 3 || !Suits(h, t))
                continue;
            bool const armour = cls == ITEM_CLASS_ARMOR, jewel = inv == INVTYPE_NECK || inv == INVTYPE_FINGER || inv == INVTYPE_TRINKET;
            bool ok = true;
            switch (type)
            {
                case CREATURE_TYPE_BEAST:   // hide, bone, claw and fang
                    ok = armour ? (inv == INVTYPE_NECK || inv == INVTYPE_TRINKET || inv == INVTYPE_CLOAK || sub == ITEM_SUBCLASS_ARMOR_LEATHER || inv == INVTYPE_SHOULDERS)
                                : (sub == ITEM_SUBCLASS_WEAPON_FIST || sub == ITEM_SUBCLASS_WEAPON_DAGGER);
                    break;
                case CREATURE_TYPE_ELEMENTAL: case CREATURE_TYPE_GAS_CLOUD:
                    ok = jewel || inv == INVTYPE_HOLDABLE || sub == ITEM_SUBCLASS_WEAPON_STAFF || (!armour && (sub == ITEM_SUBCLASS_WEAPON_WAND || sub == ITEM_SUBCLASS_WEAPON_MACE || sub == ITEM_SUBCLASS_WEAPON_MACE2));
                    break;
                case CREATURE_TYPE_MECHANICAL:
                    ok = jewel || inv == INVTYPE_HEAD || inv == INVTYPE_HANDS || inv == INVTYPE_WAIST || inv == INVTYPE_SHIELD ||
                         (!armour && (sub == ITEM_SUBCLASS_WEAPON_GUN || sub == ITEM_SUBCLASS_WEAPON_MACE || sub == ITEM_SUBCLASS_WEAPON_MACE2 || sub == ITEM_SUBCLASS_WEAPON_FIST));
                    break;
                default: break;
            }
            if (ok)
                out.push_back(key);
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    char const* QualityWord(uint32 q)
    {
        static char const* const w[] = { "poor", "common", "uncommon", "rare", "epic", "legendary", "legendary", "heirloom" };
        return w[std::min<uint32>(q, 7)];
    }

    std::string KindWord(ItemTemplate const* t)
    {
        static char const* const inv[] = { "thing", "helm", "necklace", "shoulders", "shirt", "chest piece", "belt", "leggings", "boots", "bracers", "gloves", "ring",
            "trinket", "one-handed weapon", "shield", "bow", "cloak", "two-handed weapon", "bag", "tabard", "robe", "main-hand weapon", "off-hand weapon", "held in off-hand",
            "ammo", "thrown", "gun or wand", "quiver", "relic" };
        std::string s = t->InventoryType < 29 ? inv[t->InventoryType] : "thing";
        if (t->Class == ITEM_CLASS_WEAPON)
        {
            static char const* const sub[] = { "axe", "axe", "bow", "gun", "mace", "mace", "polearm", "sword", "sword", "", "staff", "", "", "fist weapon", "", "dagger", "", "", "crossbow", "wand" };
            if (t->SubClass < 20 && *sub[t->SubClass])
                s = std::string(t->InventoryType == INVTYPE_2HWEAPON ? "two-handed " : "") + sub[t->SubClass];
        }
        else if (t->Class == ITEM_CLASS_ARMOR && t->InventoryType != INVTYPE_CLOAK && t->SubClass >= 1 && t->SubClass <= 4)
        {
            static char const* const mat[] = { "", "cloth ", "leather ", "mail ", "plate " };
            s = mat[t->SubClass] + s;
        }
        else if (t->Class == ITEM_CLASS_CONSUMABLE)
            s = t->SubClass == ITEM_SUBCLASS_SCROLL ? "scroll" : t->SubClass == ITEM_SUBCLASS_FLASK ? "flask" : t->SubClass == ITEM_SUBCLASS_ELIXIR ? "elixir" : "potion";
        return s;
    }

    // ---- asking the model -------------------------------------------------------------------------------------

    std::string const Schema = R"({"type":"object","properties":{"sense":{"type":"boolean"},"look":{"type":"integer"},"name":{"type":"string"},)"
        R"("line":{"type":"string"},"stat1":{"type":"string"},"stat2":{"type":"string"},"stat3":{"type":"string"},"curse":{"type":"string"},)"
        R"("companion":{"type":"string"},"companions":{"type":"integer"},"shape":{"type":"string"},"spell":{"type":"string"},)"
        R"("spell_when":{"type":"string","enum":["used","strike"]},"size":{"type":"string","enum":["same","smaller","bigger"]}},)"
        R"("required":["sense","look","name","line","stat1","stat2","stat3","curse","companion","companions","shape","spell","spell_when","size"]})";

    struct Stat { char const* word; uint32 type; bool rating; };
    Stat const Stats[] = { { "strength", ITEM_MOD_STRENGTH, false }, { "agility", ITEM_MOD_AGILITY, false }, { "stamina", ITEM_MOD_STAMINA, false },
        { "intellect", ITEM_MOD_INTELLECT, false }, { "spirit", ITEM_MOD_SPIRIT, false }, { "attack power", ITEM_MOD_ATTACK_POWER, false },
        { "spell power", ITEM_MOD_SPELL_POWER, false }, { "mana regeneration", ITEM_MOD_MANA_REGENERATION, false }, { "critical strike", ITEM_MOD_CRIT_RATING, true },
        { "haste", ITEM_MOD_HASTE_RATING, true }, { "hit", ITEM_MOD_HIT_RATING, true }, { "dodge", ITEM_MOD_DODGE_RATING, true }, { "parry", ITEM_MOD_PARRY_RATING, true },
        { "block", ITEM_MOD_BLOCK_RATING, true }, { "defense", ITEM_MOD_DEFENSE_SKILL_RATING, true }, { "expertise", ITEM_MOD_EXPERTISE_RATING, true },
        { "armor penetration", ITEM_MOD_ARMOR_PENETRATION_RATING, true }, { "resilience", ITEM_MOD_RESILIENCE_RATING, true } };

    // a rating is worth far more to the young: below level 20 the plain stats have to do
    uint32 StatOf(std::string const& word, uint32 level)
    {
        std::string const low = Lower(word);
        if (low.size() >= 3)
            for (Stat const& x : Stats)
                if ((low.find(x.word) != std::string::npos || std::string(x.word).find(low) == 0) && (!x.rating || level >= 20))
                    return x.type;
        return 0;
    }

    enum Kind : uint8 { FROM_RELIC, FROM_FUSION };

    struct Job
    {
        Kind kind = FROM_RELIC;
        uint32 id = 0, asked = 0, tries = 0;
        Hero hero;
        Draft draft;
        std::vector<ItemTemplate const*> looks;   // of one or several kinds: the look says what it is
        uint32 wonders = 0;        // how many fit into it
        std::string offered;       // which: c companion, s shape, p spell, z size; the first ones go before the others
        uint32 palsBefore = 0;     // companions of what went into the fire: they may become one more
        std::string prompt;
        uint32 sell = 0;
        // relic
        uint32 relic = 0;
        // fusion
        std::vector<ObjectGuid> in;
        std::string recipe, ingredients;
        uint32 ash = 0;
        bool blazing = false, toAsh = false;
        bool core = false;         // an Everember Core is among them: never fails, never plain, never written into the book
    };

    std::unordered_map<uint32, Job> g_jobs;      // world thread
    uint32 g_jobId = 0;
    std::unordered_map<uint32, std::string> g_last;   // by hero: what the last magical thing did, not offered again next time

    struct Answer { uint32 job; bool ok; std::string text; };
    std::mutex g_answerLock;
    std::vector<Answer> g_answers;

    // What a made thing can do, in words the model can build on.
    std::string Magic(uint32 entry)
    {
        std::shared_lock lock(g_madeLock);
        auto it = g_made.find(entry);
        if (it == g_made.end())
            return "";
        Made const& m = it->second;
        std::string out;
        auto add = [&out](std::string const& x) { out += (out.empty() ? "" : ", ") + x; };
        if (CreatureTemplate const* c = m.pal ? sObjectMgr->GetCreatureTemplate(m.pal) : nullptr)
            add(std::to_string(m.pals) + " x " + c->Name + " as companions while worn");
        if (m.shape) add("its wearer changes shape");
        if (m.spell) add("the spell " + SpellTitle(sSpellMgr->GetSpellInfo(m.spell)));
        if (m.size != 1.0f) add(m.size > 1.0f ? "its wearer grows" : "its wearer shrinks");
        return out;
    }

    void Compose(Job& j, std::string const& story)
    {
        // a different wind each time: left to itself a model falls into one favourite voice
        static char const* const moods[] = { "sad", "sly", "funny", "frightening", "wondrous", "tender", "grim", "absurd", "solemn", "eerie", "boastful", "homely" };
        std::ostringstream o;
        o << "You are the storyteller of a World of Warcraft realm. You invent one item that never existed before, and you decide freely what it is like. Surprise the player. "
             "This one leans towards the " << moods[Rand(0, uint32(std::size(moods)) - 1)] << ", unless the story calls for something else.\n\n" << story
          << "\nIt will be of " << QualityWord(j.draft.quality) << " quality, for " << j.hero.name << ", a level " << j.hero.level << " " << j.hero.cls << ".\n\n"
          << "WHAT IT IS\n\"look\": choose one by number. These are existing things whose appearance yours borrows; choosing one also chooses what kind of thing it becomes.\n";
        for (size_t i = 0; i < j.looks.size(); ++i)
            o << i + 1 << ". " << j.looks[i]->Name1 << " (" << KindWord(j.looks[i]) << ")\n";
        o << "\nWHAT IT DOES\nLeave a field empty (\"\") when it does not suit the thing. The realm works out the numbers, you only name things.\n"
          << "\"stat1\", \"stat2\", \"stat3\": what it strengthens, the main one first: ";
        char const* between = "";
        for (Stat const& x : Stats)
            if (!x.rating || j.hero.level >= 20)
            {
                o << between << x.word;
                between = ", ";
            }
        o << ". Choose what suits the story and a " << j.hero.cls << ", whose strongest side is " << (j.hero.stats & 4 ? "intellect" : j.hero.stats & 2 ? "strength" : "agility") << ".\n"
          << "\"curse\": one of those that it weakens instead, if the thing has a dark side or a flaw; it is then stronger elsewhere. Most things have none.\n";
        if (j.wonders)
        {
            // In a new order each time, without what the hero got last: a model likes to take the first thing it is offered.
            j.offered = "cspz";
            if (auto it = g_last.find(j.hero.guid); it != g_last.end())
                std::erase_if(j.offered, [&](char c) { return it->second.find(c) != std::string::npos && !(c == 'c' && j.palsBefore); });
            if (j.offered.empty())
                j.offered = "cspz";
            std::shuffle(j.offered.begin(), j.offered.end(), g_rng);
            o << "Wonders: it can hold up to " << std::min<size_t>(j.wonders, j.offered.size()) << " of these. Use what the story truly asks for, on any kind of thing; none if it is a plain thing after all. "
              << "Not every beast that went in has to come back to life: its nature may just as well live on in what the thing does.\n";
            for (char const c : j.offered)
                switch (c)
                {
                    case 'c':
                        o << "- \"companion\": a creature of Azeroth that walks and fights beside the wearer as long as the thing is worn, by its name in the game."
                          << " \"companions\": how many, normally 1"
                          << (j.palsBefore ? "; something in the fire already had " + std::to_string(j.palsBefore) + ", so it may be " + std::to_string(j.palsBefore + 1) : std::string()) << ".\n";
                        break;
                    case 's':
                        o << "- \"shape\": a creature of Azeroth whose shape the wearer takes while it is worn.\n";
                        break;
                    case 'p':
                        o << "- \"spell\": any spell of any class, creature or item in the game that harms, heals, shields, slows, roots, frightens, transforms or speeds up, by its name in the game. What it does must follow from the story of the thing."
                          << " \"spell_when\": \"used\" when the wearer uses the thing, \"strike\" when it may happen on a hit (weapons only).\n";
                        break;
                    default:
                        o << "- \"size\": \"smaller\" or \"bigger\", the wearer changes size while it is worn; otherwise \"same\".\n";
                }
            if (j.offered.size() < 4)
                o << "Leave every other wonder empty (\"size\": \"same\").\n";
            o << "If something that went in already had magic, you may carry it on, strengthen it or twist it.\n";
        }
        else
            o << "There is no magic in it this time: leave \"companion\", \"shape\" and \"spell\" empty and \"size\" at \"same\", and promise none in the text.\n";
        o << "\nITS WORDS\n\"name\": two to four words, at most 32 letters, a name of its own that is not in the list above; no colon.\n"
          << "\"line\": one sentence, at most 110 letters, the yellow line under the item. It hints at where the thing came from, with " << (g.tone.empty() ? "a plain voice" : g.tone)
          << ". No numbers, no game terms, nothing from our world.\n"
          << (j.kind == FROM_FUSION && !j.blazing && !j.core ? "\"sense\": true if anyone could imagine this out of those things, however odd; false only when nothing at all comes of them, not even a joke.\n"
                                                  : "\"sense\": true.\n")
          << "Write in English. Answer with the JSON object only.";
        j.prompt = o.str();
    }

    bool Ask(Job& j)
    {
        ++j.tries;
        j.asked = uint32(GameTime::GetGameTime().count());
        uint32 const id = j.id;
        auto done = [id](bool ok, std::string const& text)
        {
            std::lock_guard<std::mutex> lock(g_answerLock);
            g_answers.push_back({ id, ok, text });
        };
        return j.tries > 1 ? CoaChatBridge::GenerateJsonElsewhere(j.prompt, 500, Schema, done) : CoaChatBridge::GenerateJson(j.prompt, 500, Schema, done);
    }

    // The item is written down before anybody holds one: a number without a template would be gone at the next login.
    uint32 Keep(Made m)
    {
        std::unique_lock lock(g_madeLock);
        if (g_next > LAST_ENTRY)
        {
            LOG_ERROR("module", "Everember: all numbers for made items are used up");
            return 0;
        }
        m.entry = g_next;
        m.proto = Build(m);
        if (!m.proto)
            return 0;
        ++g_next;
        CharacterDatabase.DirectExecute("INSERT INTO `everember_item` (`entry`, `donor`, `look`, `quality`, `boost`, `sell`, `spell`, `trigger`, `cooldown`, `ppm`, `shape`, `pal`, `pals`, `size`, `stats`, `name`, `line`, `origin`, `hero`, `born`) "
            "VALUES ({}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, '{}', '{}', '{}', {}, '{}', {})", m.entry, m.donor, m.look, m.quality, m.boost, m.sell, m.spell, m.trigger, m.cooldown, m.ppm, m.shape, m.pal, m.pals, m.size,
            Sql(m.stats), Sql(m.name), Sql(m.flavor), m.origin, Sql(m.hero), m.born);
        uint32 const entry = m.entry;
        g_made.emplace(entry, std::move(m));
        return entry;
    }

    void LoadMade()
    {
        // what was taken back or forgotten is gone everywhere now: bags, banks, mail, auctions, the vendors' memory
        static std::string const dead = "IN (SELECT `guid` FROM `item_instance` WHERE `itemEntry` IN (SELECT `entry` FROM `everember_item` WHERE `dead` = 1))";
        CharacterDatabase.DirectExecute("DELETE FROM `character_inventory` WHERE `item` {}", dead);
        CharacterDatabase.DirectExecute("DELETE FROM `mail_items` WHERE `item_guid` {}", dead);
        CharacterDatabase.DirectExecute("DELETE FROM `auctionhouse` WHERE `itemguid` {}", dead);
        CharacterDatabase.DirectExecute("DELETE FROM `guild_bank_item` WHERE `item_guid` {}", dead);
        CharacterDatabase.DirectExecute("DELETE FROM `item_instance` WHERE `itemEntry` IN (SELECT `entry` FROM `everember_item` WHERE `dead` = 1)");
        CharacterDatabase.DirectExecute("DELETE FROM `recovery_item` WHERE `ItemEntry` IN (SELECT `entry` FROM `everember_item` WHERE `dead` = 1)");
        if (QueryResult r = CharacterDatabase.Query("SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = 'recovery_item_snapshot'"))
            g_snapshots = (*r)[0].Get<uint64>() != 0;
        if (g_snapshots)
            CharacterDatabase.DirectExecute("DELETE FROM `recovery_item_snapshot` WHERE `item_entry` IN (SELECT `entry` FROM `everember_item` WHERE `dead` = 1)");

        std::unique_lock lock(g_madeLock);
        g_made.clear();
        if (QueryResult r = CharacterDatabase.Query("SELECT MAX(`entry`) FROM `everember_item`"); r && !(*r)[0].IsNull())
        {
            g_next = std::max(g_next, (*r)[0].Get<uint32>() + 1);
            // now nothing points at them: the rows go as well, but for the highest number, so that none is ever given twice
            CharacterDatabase.DirectExecute("DELETE FROM `everember_item` WHERE `dead` = 1 AND `entry` < {}", g_next - 1);
        }
        if (QueryResult r = CharacterDatabase.Query("SELECT `entry`, `donor`, `look`, `quality`, `boost`, `sell`, `spell`, `trigger`, `cooldown`, `ppm`, `shape`, `pal`, `pals`, `size`, `stats`, `name`, `line`, `origin`, `hero`, `born`, `lost` FROM `everember_item` WHERE `dead` = 0"))
            do
            {
                Field* f = r->Fetch();
                Made m;
                m.entry = f[0].Get<uint32>(); m.donor = f[1].Get<uint32>(); m.look = f[2].Get<uint32>(); m.quality = f[3].Get<uint8>();
                m.boost = f[4].Get<float>(); m.sell = f[5].Get<uint32>(); m.spell = f[6].Get<int32>(); m.trigger = f[7].Get<uint8>();
                m.cooldown = f[8].Get<uint32>(); m.ppm = f[9].Get<float>(); m.shape = f[10].Get<uint32>();
                m.pal = f[11].Get<uint32>(); m.pals = f[12].Get<uint8>(); m.size = f[13].Get<float>(); m.stats = f[14].Get<std::string>();
                m.name = f[15].Get<std::string>(); m.flavor = f[16].Get<std::string>();
                m.origin = f[17].Get<uint8>(); m.hero = f[18].Get<std::string>(); m.born = f[19].Get<uint32>(); m.lost = f[20].Get<uint32>();
                uint32 const entry = m.entry;
                g_made.emplace(entry, std::move(m));
            } while (r->NextRow());
        LOG_INFO("server.loading", ">> Everember: {} made items", g_made.size());
    }

    // ---- relics -----------------------------------------------------------------------------------------------

    struct Relic { uint32 creature = 0, zone = 0, made = 0, job = 0; };
    std::unordered_map<uint32, Relic> g_relics;   // by item guid; world thread

    uint32 RelicQuality(uint32 rank)
    {
        // green, blue, epic, legendary, of a thousand
        static uint32 const odds[4][4] = { { 760, 215, 24, 1 }, { 560, 370, 65, 5 }, { 250, 580, 155, 15 }, { 60, 560, 340, 40 } };
        uint32 roll = Rand(1, 1000);
        for (uint32 q = 0; q < 4; ++q)
        {
            if (roll <= odds[rank][q])
                return ITEM_QUALITY_UNCOMMON + q;
            roll -= odds[rank][q];
        }
        return ITEM_QUALITY_UNCOMMON;
    }

    // 0 common, 1 elite, 2 rare, 3 boss
    uint32 RankOf(CreatureTemplate const* c)
    {
        return c->rank == CREATURE_ELITE_WORLDBOSS || (c->flags_extra & CREATURE_FLAG_EXTRA_DUNGEON_BOSS) ? 3 :
               c->rank == CREATURE_ELITE_RARE || c->rank == CREATURE_ELITE_RAREELITE ? 2 : c->rank == CREATURE_ELITE_ELITE ? 1 : 0;
    }

    // Where nearly everything is an elite, an elite is nothing special: the ordinary foes of a dungeon or a raid count as
    // common ones. Only its bosses and the rare stand out.
    uint32 RankAt(Creature const* c)
    {
        uint32 const rank = RankOf(c->GetCreatureTemplate());
        return rank == 1 && c->GetMap()->IsDungeon() ? 0 : rank;
    }

    // ---- cores ------------------------------------------------------------------------------------------------

    std::unordered_map<uint32, std::string> g_cores;   // by item guid: what the core remembers; world thread

    // The rarest thing there is: from a foe of any kind once in a very long while, and at the end of a saga.
    void GiveCore(Player* p, std::string const& story)
    {
        ItemTemplate const* t = sObjectMgr->GetItemTemplate(CORE);
        if (!t)
            return;
        SendRow(p, t);
        p->GetSession()->SendItemQuerySingleResponse(CORE);
        ItemPosCountVec at;
        if (p->CanStoreNewItem(NULL_BAG, NULL_SLOT, at, CORE, 1) == EQUIP_ERR_OK)
        {
            if (Item* item = p->StoreNewItem(at, CORE, true))
            {
                uint32 const id = item->GetGUID().GetCounter();
                g_cores[id] = story;
                CharacterDatabase.Execute("REPLACE INTO `everember_core` (`item`, `story`) VALUES ({}, '{}')", id, Sql(story));
                p->SendNewItem(item, 1, true, false);
            }
        }
        else
        {
            p->SendItemRetrievalMail(CORE, 1);
            Say(p, "Your bags are full: something warm waits for you in the mail.");
        }
        Send(p, "CORE");
        p->CastSpell(p, 58832, true);
        CoaChatBridge::Record(p, 0, p->GetName() + " found an Everember Core, which hardly anyone ever holds.", 7);
    }

    void LeaveCore(ObjectGuid hero, std::string story);   // handed over on the world thread

    // mod-personal-journey tells every module what happened to a hero; the end of a saga leaves a core.
    void SagaEnded(Player* p, std::string const& what)
    {
        if (!g.on || !g.reliquary || !g.coreSaga || !Real(p) || what.compare(0, 11, "Your saga \"") != 0 || what.find("came to its end") == std::string::npos)
            return;
        size_t const end = what.rfind('"');
        std::string story = "It formed at the end of the saga \"" + (end > 11 ? what.substr(11, end - 11) : std::string("of a hero")) + "\", which " + p->GetName() + " lived through.";
        if (std::string const more = CoaChatBridge::Recall(p, 0, what, 4); !more.empty())
            story += " What happened: " + Clean(more, 700);
        LeaveCore(p->GetGUID(), story);
    }

    bool StartRelic(uint32 item, Player* p)
    {
        Relic& r = g_relics[item];
        CreatureTemplate const* c = sObjectMgr->GetCreatureTemplate(r.creature);
        if (r.job || r.made || !c)
            return false;
        Job j;
        j.kind = FROM_RELIC;
        j.id = ++g_jobId;
        j.relic = item;
        j.hero = HeroOf(p);
        uint32 const rank = RankOf(c), level = j.hero.level;
        j.draft.quality = RelicQuality(rank);
        std::vector<SlotKey> slots = SlotsOf(j.hero, c->type);
        std::shuffle(slots.begin(), slots.end(), g_rng);
        if (j.hero.heirlooms && !g_heirlooms.empty() && Roll(float(g.heirloom)))
        {
            std::vector<ItemTemplate const*> fit;
            for (ItemTemplate const* t : g_heirlooms)
                if (Suits(j.hero, t) && StatsSuit(j.hero, t) && (t->AllowableClass & j.hero.classMask))
                    fit.push_back(t);
            if (!fit.empty())
            {
                j.draft.donor = Pick(fit);
                j.draft.quality = ITEM_QUALITY_HEIRLOOM;
                AddLooks(j.looks, KeyOf(j.draft.donor), 60, 12);
                if (j.looks.empty())
                    j.looks.push_back(j.draft.donor);
            }
        }
        // a few kinds of thing this creature could have left; the model says which it was
        uint32 kinds = 0;
        for (size_t i = 0; i < slots.size() && !j.draft.donor && kinds < 4; ++i)
            if (Draft probe = j.draft; PickDonor(probe, j.hero, slots[i], level, true))
            {
                AddLooks(j.looks, slots[i], level, 5);
                ++kinds;
            }
        if (j.looks.empty())
            return false;
        j.wonders = j.draft.quality == ITEM_QUALITY_HEIRLOOM ? 1 : Roll(float(g.magic[std::min<uint32>(j.draft.quality, 7)])) ? j.draft.quality - 1 : 0;

        std::ostringstream o;
        std::string zone;
        if (AreaTableEntry const* a = sAreaTableStore.LookupEntry(r.zone))
            zone = a->area_name[0];
        static char const* const sorts[] = { "", "a beast", "a dragon", "a demon", "an elemental", "a giant", "an undead", "a humanoid", "a small animal", "a machine" };
        o << j.hero.name << ", a " << j.hero.cls << ", took it from " << c->Name << (c->SubName.empty() ? "" : " <" + c->SubName + ">")
          << (c->type < 10 && *sorts[c->type] ? std::string(", ") + sorts[c->type] : std::string()) << (rank == 3 ? ", a mighty foe of its place" : rank == 2 ? ", a rare one" : "")
          << (zone.empty() ? "" : ", in " + zone) << ". The item should tell something of that creature or that place, not of the hero.\n";
        if (std::string lore = CoaChatBridge::ZoneLore(r.zone); !lore.empty())
            o << "About the place: " << lore.substr(0, 500) << "\n";
        Compose(j, o.str());
        r.job = j.id;
        Job& kept = g_jobs[j.id] = std::move(j);
        if (Ask(kept))
            return true;
        g_jobs.erase(kept.id);
        r.job = 0;
        return false;
    }

    // The veiled thing is in the bag: from now on the realm knows whose it was.
    void Found(Player* p, Item* item, uint32 creature)
    {
        uint32 const id = item->GetGUID().GetCounter();
        Relic& r = g_relics[id];
        r.creature = creature;
        r.zone = p->GetZoneId();
        CharacterDatabase.Execute("REPLACE INTO `everember_relic` (`item`, `creature`, `zone`, `made`) VALUES ({}, {}, {}, 0)", id, r.creature, r.zone);
        StartRelic(id, p);
    }

    bool Give(Player* p, uint32 entry, uint32 count, uint32 maker)
    {
        ItemTemplate const* t = sObjectMgr->GetItemTemplate(entry);
        if (!t)
            return false;
        SendRow(p, t);
        p->GetSession()->SendItemQuerySingleResponse(entry);
        ItemPosCountVec at;
        if (p->CanStoreNewItem(NULL_BAG, NULL_SLOT, at, entry, count) != EQUIP_ERR_OK)
        {
            p->SendItemRetrievalMail(entry, count);
            Say(p, "Your bags are full: it is in the mail.");
            return true;
        }
        if (Item* item = p->StoreNewItem(at, entry, true))
        {
            if (maker && t->InventoryType)
            {
                item->SetGuidValue(ITEM_FIELD_CREATOR, ObjectGuid::Create<HighGuid::Player>(maker));
                item->SetState(ITEM_CHANGED, p);
            }
            p->SendNewItem(item, count, true, false);
        }
        return true;
    }

    void Unveil(Player* p, ObjectGuid guid)
    {
        Item* item = p->GetItemByGuid(guid);
        if (!item || item->GetEntry() != RELIC)
            return;
        uint32 const id = guid.GetCounter();
        auto it = g_relics.find(id);
        if (it == g_relics.end() || !it->second.creature)
        {
            // given by a game master or older than the module's memory: it belongs to the land the hero stands in
            Say(p, "This one has forgotten where it came from. It crumbles.");
            p->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);
            Give(p, ASH, 1, 0);
            return;
        }
        Relic& r = it->second;
        if (!r.made)
        {
            if (!r.job && !StartRelic(id, p))
                Say(p, "The embers stay cold. The realm's storyteller does not answer; try again in a while.");
            else
                Say(p, "Something moves under the ash. Give it a moment more.");
            return;
        }
        uint32 const made = r.made;
        p->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);
        CharacterDatabase.Execute("DELETE FROM `everember_relic` WHERE `item` = {}", id);
        g_relics.erase(it);
        Give(p, made, 1, 0);
        Send(p, "UNVEIL\t" + std::to_string(made));
        p->CastSpell(p, 58832, true);   // a harmless burst of light
        if (ItemTemplate const* t = sObjectMgr->GetItemTemplate(made); t && t->Quality >= ITEM_QUALITY_EPIC)
            CoaChatBridge::Record(p, 0, p->GetName() + " unveiled " + t->Name1 + ", a thing nobody had ever seen.", t->Quality >= ITEM_QUALITY_LEGENDARY ? 8 : 6);
    }

    // ---- the reliquary ----------------------------------------------------------------------------------------

    struct Recipe { uint32 entry = 0, count = 1, finder = 0; std::string by, text; };
    std::map<std::string, Recipe> g_recipes;
    std::unordered_map<uint32, std::set<std::string>> g_known;
    std::unordered_map<uint32, uint32> g_busy, g_minute, g_asks;   // hero -> job; asks a minute

    // The embers in the reliquary, one store for each hero: no thing in the bags, nothing to trade.
    std::unordered_map<uint32, uint32> g_fire;

    uint32 Embers(uint32 hero)
    {
        auto it = g_fire.find(hero);
        return it == g_fire.end() ? g.begin : it->second;
    }

    void SetEmbers(Player* p, uint32 now)
    {
        uint32 const me = p->GetGUID().GetCounter(), before = Embers(me);
        now = std::min(now, std::max(g.most, before));
        g_fire[me] = now;
        CharacterDatabase.Execute("REPLACE INTO `everember_fire` (`guid`, `embers`) VALUES ({}, {})", me, now);
        Send(p, "FIRE\t" + std::to_string(now) + "\t" + std::to_string(now > before ? now - before : 0));
    }

    uint32 CostOf(bool blazing) { return blazing ? g.blazing : g.gentle; }

    void Pay(Player* p, uint32 cost)
    {
        if (uint32 const have = Embers(p->GetGUID().GetCounter()); cost)
            SetEmbers(p, have - std::min(have, cost));
    }

    // Plain weapons and armour count by their kind and their tens of levels, everything else as itself.
    std::string PartOf(ItemTemplate const* t)
    {
        if (t->Quality <= ITEM_QUALITY_NORMAL && (t->Class == ITEM_CLASS_WEAPON || t->Class == ITEM_CLASS_ARMOR) && t->InventoryType)
            return "k" + std::to_string(KeyOf(t)) + "." + std::to_string(t->RequiredLevel / 10);
        return std::to_string(t->ItemId);
    }

    std::string PartName(ItemTemplate const* t)
    {
        if (t->Quality <= ITEM_QUALITY_NORMAL && (t->Class == ITEM_CLASS_WEAPON || t->Class == ITEM_CLASS_ARMOR) && t->InventoryType)
            return "Plain " + KindWord(t) + (t->RequiredLevel >= 10 ? " (" + std::to_string(t->RequiredLevel / 10 * 10) + "+)" : "");
        return t->Name1;
    }

    char const* WhyNot(Player* p, Item* i)
    {
        ItemTemplate const* t = i->GetTemplate();
        if (i->IsEquipped()) return "Take it off first.";
        if (i->IsInTrade()) return "It is being traded.";
        if (i->IsNotEmptyBag()) return "The bag is not empty.";
        if (t->Class == ITEM_CLASS_QUEST || t->StartQuest || t->Bonding == BIND_QUEST_ITEM || t->Bonding == BIND_QUEST_ITEM1) return "Somebody is waiting for that. No quest items.";
        if (t->ItemId == 6948 || t->ItemId == RELIC || (t->ItemId >= 9901001 && t->ItemId <= 9901002)) return "The reliquary will not take that.";
        if (t->ItemId == ASH) return "Ash feeds the fire. It has its own place below.";
        if (t->Class == ITEM_CLASS_KEY || t->Class == ITEM_CLASS_CONTAINER || t->Class == ITEM_CLASS_MONEY || t->IsCurrencyToken() || t->HasFlag(ITEM_FLAG_NO_USER_DESTROY)) return "The reliquary will not take that.";
        for (auto const& s : t->Spells)   // mounts and companions stay out of the fire
            if (SpellInfo const* si = s.SpellId > 0 ? sSpellMgr->GetSpellInfo(s.SpellId) : nullptr; si && s.SpellTrigger == ITEM_SPELLTRIGGER_LEARN_SPELL_ID)
                return "No mounts and no companions.";
        (void)p;
        return nullptr;
    }

    // Where a recipe stands in the book: Weapons > Daggers.
    std::pair<std::string, std::string> ShelfOf(ItemTemplate const* t)
    {
        static char const* const weapons[] = { "Axes", "Two-Handed Axes", "Bows", "Guns", "Maces", "Two-Handed Maces", "Polearms", "Swords", "Two-Handed Swords", "Other", "Staves",
            "Other", "Other", "Fist Weapons", "Other", "Daggers", "Other", "Other", "Crossbows", "Wands" };
        static char const* const slots[] = { "Other", "Head", "Necklaces", "Shoulders", "Other", "Chest", "Waist", "Legs", "Feet", "Wrists", "Hands", "Rings", "Trinkets", "Other", "Shields",
            "Other", "Cloaks", "Other", "Other", "Other", "Chest", "Other", "Other", "Held in Off-Hand" };
        if (t->ItemId == ASH) return { "Ash", "Only ash" };
        if (t->Class == ITEM_CLASS_WEAPON) return { "Weapons", t->SubClass < 20 ? weapons[t->SubClass] : "Other" };
        if (t->Class == ITEM_CLASS_ARMOR)
        {
            uint32 const inv = t->InventoryType;
            bool const jewel = inv == INVTYPE_NECK || inv == INVTYPE_FINGER || inv == INVTYPE_TRINKET;
            return { jewel ? "Jewellery" : "Armour", inv < 24 ? slots[inv] : "Other" };
        }
        std::string kind = KindWord(t);
        kind[0] = char(std::toupper(kind[0]));
        return { "Drinks and Scrolls", kind + "s" };
    }

    void SendBook(Player* p, std::string const& key)
    {
        Recipe const& r = g_recipes[key];
        ItemTemplate const* t = sObjectMgr->GetItemTemplate(r.entry);
        if (!t)
            return;
        SendRow(p, t);
        auto const [branch, twig] = ShelfOf(t);
        Send(p, "BOOK\t" + key + "\t" + std::to_string(r.entry) + "\t" + std::to_string(t->Quality) + "\t" + branch + "\t" + twig + "\t" + t->Name1 + "\t" + r.by + "\t" + r.text);
    }

    void Learn(Player* p, std::string const& key)
    {
        if (g_known[p->GetGUID().GetCounter()].insert(key).second)
        {
            CharacterDatabase.Execute("INSERT IGNORE INTO `everember_known` (`guid`, `recipe`) VALUES ({}, '{}')", p->GetGUID().GetCounter(), Sql(key));
            SendBook(p, key);
        }
    }

    // One of each thing goes into the fire, now that something came of it.
    bool Burn(Player* p, std::vector<ObjectGuid> const& in, uint32 ash)
    {
        std::map<ObjectGuid, uint32> need;
        for (ObjectGuid g2 : in) ++need[g2];
        for (auto const& [guid, n] : need)
        {
            Item* i = p->GetItemByGuid(guid);
            if (!i || i->GetCount() < n || WhyNot(p, i))
                return false;
        }
        if (ash && p->GetItemCount(ASH) < ash)
            return false;
        for (auto const& [guid, n] : need)
            if (Item* i = p->GetItemByGuid(guid))
            {
                uint32 count = n;
                p->DestroyItemCount(i, count, true);
            }
        if (ash)
            p->DestroyItemCount(ASH, ash, true);
        return true;
    }

    char const* const FAILED = "Only ash this time.|nIt may work another time.";

    void Fail(Player* p, std::string const& why) { Send(p, "FAIL\t" + why); }

    // What a failure takes: all but the things to wear and to wield.
    std::vector<ObjectGuid> Lost(Player* p, std::vector<ObjectGuid> const& in, bool blazing)
    {
        if (g.keepGear < (blazing ? 2u : 1u))
            return in;
        std::vector<ObjectGuid> out;
        for (ObjectGuid const& id : in)
        {
            Item* i = p->GetItemByGuid(id);
            ItemTemplate const* t = i ? i->GetTemplate() : nullptr;
            if (!t || (t->Class != ITEM_CLASS_WEAPON && t->Class != ITEM_CLASS_ARMOR) || !WearableSlot(t->InventoryType))
                out.push_back(id);        // one that is gone stays in the list, so that it is noticed
        }
        return out;
    }

    char const* Failed(size_t lost, size_t in) { return lost < in ? "Only ash this time.|nWhat can be worn came out unharmed." : FAILED; }

    void Finish(Player* p, std::vector<ObjectGuid> const& in, bool blazing, uint32 ash, uint32 entry, uint32 count, uint32 maker, std::string const& word = "")
    {
        if (!Burn(p, in, ash))
            return Fail(p, "The things you laid in are no longer there. Nothing was lost.");
        Pay(p, CostOf(blazing));
        Give(p, entry, count, maker);
        ItemTemplate const* t = sObjectMgr->GetItemTemplate(entry);
        Send(p, "DONE\t" + std::to_string(entry) + "\t" + std::to_string(count) + "\t" + (!word.empty() ? word : t ? t->Name1 : ""));
    }

    void Combine(Player* p, bool blazing, uint32 ash, std::vector<std::pair<uint8, uint8>> const& places)
    {
        uint32 const me = p->GetGUID().GetCounter();
        if (!g.reliquary) return Fail(p, "The reliquary sleeps on this realm.");
        if (g_busy.count(me)) return Fail(p, "It is still burning.");
        if (p->IsInCombat() || !p->IsAlive()) return Fail(p, "Not in the middle of a fight.");
        if (Embers(me) < CostOf(blazing)) return Fail(p, "The fire is too low. It needs " + std::to_string(CostOf(blazing)) + " embers: slain foes leave them.");
        if (places.size() < 2 || places.size() > MAX_IN) return Fail(p, "Lay in two to four things.");
        ash = blazing ? std::min({ ash, MAX_ASH, p->GetItemCount(ASH) }) : 0;

        Job j;
        j.kind = FROM_FUSION;
        j.blazing = blazing;
        j.ash = ash;
        std::vector<ItemTemplate const*> parts;
        std::map<ObjectGuid, uint32> need;
        std::string memory;
        for (auto const& [bag, slot] : places)
        {
            Item* i = p->GetItemByPos(bag, slot);
            if (!i) return Fail(p, "One of the things is gone.");
            if (char const* why = WhyNot(p, i)) return Fail(p, i->GetTemplate()->Name1 + ": " + why);
            if (++need[i->GetGUID()] > i->GetCount()) return Fail(p, "You do not have that many of " + i->GetTemplate()->Name1 + ".");
            j.in.push_back(i->GetGUID());
            if (i->GetEntry() == CORE)
            {
                if (j.core) return Fail(p, "One core is enough. Two would not get along.");
                j.core = true;
                auto it = g_cores.find(i->GetGUID().GetCounter());
                memory = it != g_cores.end() && !it->second.empty() ? it->second : "Nobody knows any more where it came from.";
            }
            parts.push_back(i->GetTemplate());
        }
        std::vector<std::string> keys, names;
        for (ItemTemplate const* t : parts) { keys.push_back(PartOf(t)); names.push_back(PartName(t)); }
        std::sort(keys.begin(), keys.end());
        std::sort(names.begin(), names.end());
        for (size_t i = 0; i < keys.size(); ++i)
        {
            j.recipe += (i ? "+" : "") + keys[i];
            j.ingredients += (i ? " + " : "") + names[i];
        }

        // the gentle flame always gives the same for the same: what somebody found before is there at once
        if (!blazing && !j.core)
            if (auto it = g_recipes.find(j.recipe); it != g_recipes.end() && it->second.entry != ASH && sObjectMgr->GetItemTemplate(it->second.entry))
            {
                Finish(p, j.in, false, 0, it->second.entry, it->second.count, it->second.finder);
                Learn(p, j.recipe);
                return;
            }

        // and what a profession already makes of these things is no riddle either
        if (!blazing && !j.core)
        {
            std::vector<uint32> things;
            for (ItemTemplate const* t : parts) things.push_back(t->ItemId);
            if (auto const [made, count] = CraftLink::Known(things); made && sObjectMgr->GetItemTemplate(made))
            {
                Finish(p, j.in, false, 0, made, count, 0, sObjectMgr->GetItemTemplate(made)->Name1 + "|nA craft of its own already knows this one.");
                return;
            }
        }

        uint32 const minute = uint32(GameTime::GetGameTime().count() / 60);
        if (g_minute[me] != minute) { g_minute[me] = minute; g_asks[me] = 0; }
        if (++g_asks[me] > g.perMinute) return Fail(p, "The embers need a moment to breathe.");

        // Bad luck. It is not written down: the same things may well work the next time.
        if (!j.core && Roll(blazing ? float(g.failBlazing) - 1.5f * ash : float(g.failGentle)))
        {
            std::vector<ObjectGuid> const lost = Lost(p, j.in, blazing);
            Finish(p, lost, blazing, ash, ASH, blazing ? Rand(1, 3) : 1, 0, Failed(lost.size(), j.in.size()));
            return;
        }

        j.hero = HeroOf(p);
        // the finest piece of gear says what comes out; its like among the rest lifts it
        ItemTemplate const* anchor = nullptr;
        uint32 level = 1, quality = ITEM_QUALITY_NORMAL, alike = 0;
        bool drink = false, gear = false;
        for (ItemTemplate const* t : parts)
        {
            if (t->ItemId == CORE)
                continue;
            j.sell += t->SellPrice;
            quality = std::max<uint32>(quality, std::min<uint32>(t->Quality, ITEM_QUALITY_LEGENDARY));
            drink = drink || t->Class == ITEM_CLASS_CONSUMABLE || t->Class == ITEM_CLASS_REAGENT;
            if ((t->Class == ITEM_CLASS_WEAPON || t->Class == ITEM_CLASS_ARMOR) && g_gear.count(KeyOf(t)))
            {
                gear = true;
                if (!anchor || std::tie(t->Quality, t->ItemLevel, t->ItemId) > std::tie(anchor->Quality, anchor->ItemLevel, anchor->ItemId))
                    anchor = t;
            }
            level = std::max(level, t->RequiredLevel ? t->RequiredLevel : std::min<uint32>(p->GetLevel(), t->ItemLevel > 5 ? t->ItemLevel - 5 : 1));
        }
        level = j.core ? p->GetLevel() : std::min<uint32>(level, p->GetLevel());
        j.hero.level = level;
        for (ItemTemplate const* t : parts)
            if (t->ItemId != CORE)
                alike += std::min<uint32>(t->Quality, ITEM_QUALITY_LEGENDARY) >= quality;
        if (quality < ITEM_QUALITY_UNCOMMON) quality = ITEM_QUALITY_UNCOMMON;
        else if (alike >= (quality == ITEM_QUALITY_UNCOMMON ? 2u : quality == ITEM_QUALITY_RARE ? 3u : 5u)) ++quality;
        bool const great = blazing && Roll(25.0f + 2.0f * ash);
        if (great) quality = std::min<uint32>(quality + 1, alike >= 3 || quality < ITEM_QUALITY_EPIC ? ITEM_QUALITY_LEGENDARY : ITEM_QUALITY_EPIC);
        // a core makes at least an epic thing of anything; what is epic already may become a legend
        if (j.core)
            quality = quality >= ITEM_QUALITY_LEGENDARY || (quality == ITEM_QUALITY_EPIC && Roll(50.0f)) ? ITEM_QUALITY_LEGENDARY : ITEM_QUALITY_EPIC;
        j.draft.quality = quality;

        // magic that went in may live on; otherwise it takes luck, more of it the plainer the thing
        bool fed = false;
        for (ItemTemplate const* t : parts)
            fed = fed || !Magic(t->ItemId).empty();
        if (great || fed || j.core || Roll(float(g.melted[quality])))
            j.wonders = std::min<uint32>(quality - 1 + (great ? 1 : 0), 4);
        if (gear)
            AddLooks(j.looks, KeyOf(anchor), level, 14);
        else
        {
            // nothing worn went in: jewellery, a cloak, something to hold, or a drink - the model's choice
            std::vector<SlotKey> jewels;
            for (auto const& [k, v] : g_gear)
                if (uint32 const inv = k & 255; (k >> 16) == ITEM_CLASS_ARMOR && v.size() > 5 &&
                    (inv == INVTYPE_NECK || inv == INVTYPE_FINGER || inv == INVTYPE_TRINKET || inv == INVTYPE_HOLDABLE || inv == INVTYPE_CLOAK))
                    jewels.push_back(k);
            std::sort(jewels.begin(), jewels.end());
            for (SlotKey k : jewels)
                AddLooks(j.looks, k, level, 3);
            std::vector<ItemTemplate const*> drinks;
            for (uint32 back : { 12u, 80u })
            {
                drinks.clear();
                for (ItemTemplate const* t : g_potions)
                    if (t->RequiredLevel <= level && t->RequiredLevel + back >= level)
                        drinks.push_back(t);
                if (drinks.size() >= 6)
                    break;
            }
            std::shuffle(drinks.begin(), drinks.end(), g_rng);
            if (drinks.size() > (drink ? 8u : 4u))
                drinks.resize(drink ? 8 : 4);
            if (!j.core)   // nobody wants to drink a core
                j.looks.insert(j.looks.end(), drinks.begin(), drinks.end());
        }
        if (j.looks.empty())
            return Fail(p, "Nothing would come of that.");
        for (ItemTemplate const* t : parts)
        {
            std::shared_lock lock(g_madeLock);
            if (auto it = g_made.find(t->ItemId); it != g_made.end())
                j.palsBefore = std::max(j.palsBefore, it->second.pals);
        }

        std::ostringstream o;
        o << j.hero.name << ", a " << j.hero.cls << ", melted these things together in an old box of living embers" << (blazing ? ", over a roaring flame" : "") << ":\n";
        for (ItemTemplate const* t : parts)
        {
            if (t->ItemId == CORE)
                continue;
            o << "- " << t->Name1 << " (" << QualityWord(t->Quality) << (t->InventoryType ? " " + KindWord(t) : "") << ")" << (t->Description.empty() ? "" : ": " + t->Description.substr(0, 120));
            if (std::string const magic = Magic(t->ItemId); !magic.empty())
                o << " Its magic: " << magic << ".";
            o << "\n";
        }
        o << "The result must be recognisable as made from them: every one of them should echo somewhere in its name, its line or what it does. A finer version of something that went in is a good answer, too.\n";
        if (j.core)
            o << "At its heart lies an Everember Core, the rarest thing a hero can find. It remembers: " << memory
              << "\nThis memory is what the item is really about; the other things only give it a body. Make it worthy of a legend: a grand, serious piece.\n";
        Compose(j, o.str());
        j.id = ++g_jobId;
        Job& kept = g_jobs[j.id] = std::move(j);
        uint32 const id = kept.id;
        if (!Ask(kept))
        {
            g_jobs.erase(id);
            return Fail(p, "The embers stay cold: the realm's storyteller does not answer. Nothing was lost.");
        }
        g_busy[me] = id;
        Send(p, "BURN");
    }

    // ---- the answer -------------------------------------------------------------------------------------------

    bool NameTaken(Job const& j, std::string const& name)
    {
        for (ItemTemplate const* t : j.looks) if (t->Name1 == name) return true;
        return false;
    }

    void Drop(uint32 id, std::string const& why)
    {
        auto it = g_jobs.find(id);
        if (it == g_jobs.end())
            return;
        Job const& j = it->second;
        LOG_WARN("module", "Everember: no item for {} ({})", j.hero.name, why);
        if (j.kind == FROM_RELIC)
        {
            if (auto r = g_relics.find(j.relic); r != g_relics.end())
                r->second.job = 0;   // a click asks again
        }
        else
        {
            g_busy.erase(j.hero.guid);
            if (Player* p = ObjectAccessor::FindPlayerByLowGUID(j.hero.guid))
                Fail(p, "The embers found no words for it. Nothing was lost; try again.");
        }
        g_jobs.erase(it);
    }

    void Answered(Answer const& a)
    {
        auto it = g_jobs.find(a.job);
        if (it == g_jobs.end())
            return;
        Job& j = it->second;
        std::string const name = Clean(JsonField(a.text, "name"), 40);
        std::string const line = Clean(JsonField(a.text, "line"), 150);
        if (!a.ok || name.size() < 3 || line.size() < 8 || NameTaken(j, name))
        {
            if (j.tries < 3 && Ask(j))
                return;
            return Drop(a.job, a.ok ? "unusable answer: " + a.text.substr(0, 200) : "the model did not answer");
        }
        bool const nonsense = j.kind == FROM_FUSION && !j.blazing && !j.core && JsonField(a.text, "sense") == "false";
        uint32 const number = uint32(std::strtoul(JsonField(a.text, "look").c_str(), nullptr, 10));
        ItemTemplate const* look = j.looks[number && number <= j.looks.size() ? number - 1 : 0];
        uint32 const level = j.hero.level;

        // what it called by name, found in the realm; a name nobody knows goes back once with a hint
        bool const magic = j.wonders && !nonsense && look->Class != ITEM_CLASS_CONSUMABLE;
        auto wish = [&](char c, char const* field) { return j.offered.find(c) == std::string::npos ? std::string() : Clean(JsonField(a.text, field), 40); };
        std::string const wantPal = wish('c', "companion"), wantShape = wish('s', "shape"), wantSpell = wish('p', "spell"), size = wish('z', "size");
        CreatureTemplate const* pal = magic ? FindCreature(wantPal, level) : nullptr;
        CreatureTemplate const* shape = magic ? FindCreature(wantShape, level) : nullptr;
        SpellInfo const* spell = magic ? FindSpell(wantSpell, level) : nullptr;
        if (magic && j.tries < 2)
        {
            std::string unknown;
            auto check = [&unknown](std::string const& want, bool got)
            {
                if (want.size() > 2 && !got)
                    unknown += "\nThe realm knows nothing like \"" + want + "\" that would fit this level: choose something else, or leave it empty.";
            };
            check(wantPal, pal);
            check(wantShape, shape);
            check(wantSpell, spell);
            if (!unknown.empty())
            {
                j.prompt += unknown;
                if (Ask(j))
                    return;
            }
        }

        Made m;
        uint32 entry = ASH, count = 1;
        if (!nonsense)
        {
            m.name = name;
            m.flavor = line;
            m.look = look->ItemId;
            m.quality = j.draft.quality;
            if (look->Class == ITEM_CLASS_CONSUMABLE)
            {
                m.donor = look->ItemId;
                m.quality = std::max<uint32>(look->Quality, std::min<uint32>(m.quality, ITEM_QUALITY_RARE));
                count = Rand(1, 3);
                m.sell = std::min(look->SellPrice, j.sell / count);
            }
            else
            {
                if (!j.draft.donor && !PickDonor(j.draft, j.hero, KeyOf(look), level, true) && !PickDonor(j.draft, j.hero, KeyOf(look), level, false))
                    j.draft.donor = look;
                m.donor = j.draft.donor->ItemId;
                m.boost = j.draft.boost;
                m.sell = j.kind == FROM_FUSION ? std::min(j.draft.donor->SellPrice, j.sell) : j.draft.donor->SellPrice;
                std::set<uint32> used;
                for (char const* field : { "stat1", "stat2", "stat3" })
                    if (uint32 const type = StatOf(JsonField(a.text, field), level); type && used.insert(type).second)
                        m.stats += (m.stats.empty() ? "" : ",") + std::to_string(type);
                if (uint32 const curse = StatOf(JsonField(a.text, "curse"), level); curse && !m.stats.empty() && !used.count(curse))
                    m.stats += "|" + std::to_string(curse);

                uint32 room = magic ? j.wonders : 0;
                std::string worn, got;
                for (char const c : j.offered)
                {
                    if (c == 'c' && pal && room)
                    {
                        --room;
                        got += c;
                        uint32 const asked = uint32(std::strtoul(JsonField(a.text, "companions").c_str(), nullptr, 10));
                        uint32 const usual = m.quality >= ITEM_QUALITY_EPIC ? 3 : m.quality == ITEM_QUALITY_RARE ? 2 : 1;
                        uint32 const most = std::max<uint32>(1, std::min(g.companions, std::max(usual, j.palsBefore ? j.palsBefore + 1 : 0)));
                        m.pal = pal->Entry;
                        m.pals = std::clamp<uint32>(asked, 1, most);
                        worn += m.pals == 1 ? " " + pal->Name + " walks with you." : " " + std::to_string(m.pals) + " x " + pal->Name + " walk with you.";
                    }
                    if (c == 's' && shape && room)
                    {
                        --room;
                        got += c;
                        m.shape = shape->Models.front().CreatureDisplayID;
                        worn += " You take the shape of " + shape->Name + ".";
                    }
                    if (c == 'p' && spell && room)
                    {
                        --room;
                        got += c;
                        bool const strike = look->Class == ITEM_CLASS_WEAPON && JsonField(a.text, "spell_when") == "strike" && !spell->IsPositive();
                        m.spell = int32(spell->Id);
                        m.trigger = strike ? ITEM_SPELLTRIGGER_CHANCE_ON_HIT : ITEM_SPELLTRIGGER_ON_USE;
                        m.ppm = strike ? 1.5f : 0.0f;
                        m.cooldown = 90 * IN_MILLISECONDS;
                    }
                    if (c == 'z' && room && (size == "smaller" || size == "bigger"))
                    {
                        --room;
                        got += c;
                        m.size = size == "bigger" ? 1.3f : 0.7f;
                        worn += size == "bigger" ? " You grow." : " You shrink.";
                    }
                }
                if (!got.empty())
                    g_last[j.hero.guid] = got;
                if (!worn.empty())
                    m.flavor += " (Worn:" + worn + ")";
            }
            m.origin = j.kind == FROM_RELIC ? 1 : 2;
            m.hero = j.hero.name;
            m.born = uint32(GameTime::GetGameTime().count());
            entry = Keep(std::move(m));
            if (!entry)
                return Drop(a.job, "could not keep it");
        }

        Player* p = ObjectAccessor::FindPlayerByLowGUID(j.hero.guid);
        if (j.kind == FROM_RELIC)
        {
            if (auto r = g_relics.find(j.relic); r != g_relics.end())
            {
                r->second.made = entry;
                r->second.job = 0;
                CharacterDatabase.Execute("UPDATE `everember_relic` SET `made` = {} WHERE `item` = {}", entry, j.relic);
                if (p)
                    Send(p, "READY");
            }
        }
        else
        {
            g_busy.erase(j.hero.guid);
            if (p)
            {
                std::vector<ObjectGuid> const lost = nonsense ? Lost(p, j.in, j.blazing) : j.in;
                if (!Burn(p, lost, j.ash))
                    Fail(p, "The things you laid in are no longer there. Nothing was lost.");
                else
                {
                    Pay(p, CostOf(j.blazing));
                    if (!j.blazing && !j.core && !nonsense)   // a failure closes nothing: the same things may be tried again
                    {
                        Recipe r;
                        r.entry = entry; r.count = count; r.finder = j.hero.guid; r.by = j.hero.name; r.text = j.ingredients;
                        g_recipes[j.recipe] = r;
                        CharacterDatabase.Execute("REPLACE INTO `everember_recipe` (`recipe`, `entry`, `count`, `finder`, `finder_name`, `ingredients`) VALUES ('{}', {}, {}, {}, '{}', '{}')",
                            Sql(j.recipe), r.entry, r.count, r.finder, Sql(r.by), Sql(r.text));
                    }
                    Give(p, entry, count, j.hero.guid);
                    ItemTemplate const* t = sObjectMgr->GetItemTemplate(entry);
                    Send(p, "DONE\t" + std::to_string(entry) + "\t" + std::to_string(count) + "\t" + (nonsense ? std::string(Failed(lost.size(), j.in.size())) : (t ? t->Name1 : "") + "\tNEW"));
                    if (!j.blazing && !j.core && !nonsense)
                        Learn(p, j.recipe);
                }
            }
        }
        g_jobs.erase(a.job);
    }

    // ---- taking things back -----------------------------------------------------------------------------------

    // Every copy in the bags and the bank of a hero in the world.
    void TakeFrom(Player* p, std::function<bool(uint32)> const& which)
    {
        std::vector<Item*> gone;
        auto one = [&](Item* i) { if (i && Ours(i->GetEntry()) && which(i->GetEntry())) gone.push_back(i); };
        for (uint8 s = EQUIPMENT_SLOT_START; s < BANK_SLOT_BAG_END; ++s)
        {
            Item* i = p->GetItemByPos(INVENTORY_SLOT_BAG_0, s);
            one(i);
            if (Bag* bag = i ? i->ToBag() : nullptr)
                for (uint32 b = 0; b < bag->GetBagSize(); ++b)
                    one(bag->GetItemByPos(uint8(b)));
        }
        for (Item* i : gone)
            p->DestroyItem(i->GetBagSlot(), i->GetSlot(), true);
    }

    bool Dead(uint32 entry)
    {
        std::shared_lock lock(g_madeLock);
        auto it = g_made.find(entry);
        return it != g_made.end() && it->second.dead;
    }

    // An empty `only`: everything there is. The template stays in memory until the restart (mail, auctions and guild banks may
    // still hold a copy); the next start removes those too. Heroes who are away lose theirs when they log in.
    uint32 TakeBack(std::set<uint32> const& only)
    {
        std::vector<uint32> all;
        {
            std::unique_lock lock(g_madeLock);
            for (auto& [entry, m] : g_made)
                if (!m.dead && (only.empty() || only.count(entry)))
                {
                    m.dead = true;
                    all.push_back(entry);
                }
        }
        if (!only.empty() && all.empty())
            return 0;
        if (!only.empty())
            for (uint32 entry : all)
                CharacterDatabase.Execute("UPDATE `everember_item` SET `dead` = 1 WHERE `entry` = {}", entry);
        else
            CharacterDatabase.Execute("UPDATE `everember_item` SET `dead` = 1");
        bool books = false;
        for (auto it = g_recipes.begin(); it != g_recipes.end();)
            if (only.empty() || only.count(it->second.entry))
            {
                CharacterDatabase.Execute("DELETE FROM `everember_recipe` WHERE `recipe` = '{}'", Sql(it->first));
                CharacterDatabase.Execute("DELETE FROM `everember_known` WHERE `recipe` = '{}'", Sql(it->first));
                for (auto& [hero, keys] : g_known) keys.erase(it->first);
                it = g_recipes.erase(it);
                books = true;
            }
            else
                ++it;
        // relics that would have become such a thing start over
        for (auto& [item, r] : g_relics)
            if (r.made && (only.empty() || only.count(r.made)))
            {
                r.made = 0;
                CharacterDatabase.Execute("UPDATE `everember_relic` SET `made` = 0 WHERE `item` = {}", item);
            }
        for (auto const& [guid, p] : ObjectAccessor::GetPlayers())
            if (p && p->IsInWorld())
            {
                TakeFrom(p, [&only](uint32 entry) { return only.empty() || only.count(entry) != 0; });
                if (books && Real(p))
                {
                    Send(p, "FORGET");
                    for (std::string const& key : g_known[p->GetGUID().GetCounter()])
                        if (g_recipes.count(key))
                            SendBook(p, key);
                }
            }
        return uint32(all.size());
    }

    // ---- the weapon that grows with a saga (mod-personal-journey asks for it) -------------------------------------

    // The kind of weapon a hero goes by: what they hold now, else one they can wield and whose makers meant their kind.
    SlotKey SagaKind(Player* p, Hero const& h)
    {
        if (Item* now = p->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND))
            if (auto it = g_gear.find(KeyOf(now->GetTemplate())); it != g_gear.end() && it->second.size() >= 3 && now->GetTemplate()->Class == ITEM_CLASS_WEAPON)
                return it->first;
        std::vector<SlotKey> can;
        for (auto const& [key, v] : g_gear)
            if (key >> 16 == ITEM_CLASS_WEAPON && v.size() >= 10 && Suits(h, v.front()) && (key & 255) != INVTYPE_WEAPONOFFHAND &&
                std::any_of(v.begin(), v.end(), [&h](ItemTemplate const* t) { return t->StatsCount && StatsSuit(h, t); }))
                can.push_back(key);
        std::sort(can.begin(), can.end());
        return can.empty() ? 0 : Pick(can);
    }

    std::string SagaKindWord(Player* p)
    {
        if (!g.on || !Real(p))
            return "";
        SlotKey const key = SagaKind(p, HeroOf(p));
        auto it = g_gear.find(key);
        return key && it != g_gear.end() ? KindWord(it->second.front()) : "";
    }

    uint32 ForgeSaga(Player* p, std::string const& name, std::string const& line, std::string const& power, uint32 quality, uint32 before)
    {
        if (!g.on || !Real(p) || name.size() < 3)
            return 0;
        Hero const h = HeroOf(p);
        ItemTemplate const* old = before ? sObjectMgr->GetItemTemplate(before) : nullptr;
        SlotKey const key = old ? KeyOf(old) : SagaKind(p, h);
        Draft d;
        d.quality = std::clamp<uint32>(quality, ITEM_QUALITY_NORMAL, ITEM_QUALITY_EPIC);
        if (!key || (!PickDonor(d, h, key, h.level, true) && !PickDonor(d, h, key, h.level, false)))
            return 0;
        // plain at first, grander each time: a look of the quality it has now
        std::vector<ItemTemplate const*> looks;
        for (ItemTemplate const* t : g_gear[key])
            if (t->Quality == d.quality && t->ItemLevel <= Highest(h.level) + d.quality * 12 && (!old || t->DisplayInfoID != old->DisplayInfoID))
                looks.push_back(t);
        Made m;
        m.name = Clean(name, 48);
        m.flavor = Clean(line, 160);
        m.donor = d.donor->ItemId;
        m.look = looks.empty() ? d.donor->ItemId : Pick(looks)->ItemId;
        m.quality = d.quality;
        m.boost = d.boost;
        if (d.quality >= ITEM_QUALITY_UNCOMMON)
        {
            uint32 const body = d.donor->InventoryType == INVTYPE_RANGED || d.donor->InventoryType == INVTYPE_RANGEDRIGHT || (h.stats & 1) ? uint32(ITEM_MOD_AGILITY)
                              : (h.stats & 4) ? uint32(ITEM_MOD_INTELLECT) : uint32(ITEM_MOD_STRENGTH);
            m.stats = std::to_string((h.stats & 4) && !(h.stats & 3) ? uint32(ITEM_MOD_INTELLECT) : body) + "," + std::to_string(uint32(ITEM_MOD_STAMINA));
            if (d.quality >= ITEM_QUALITY_RARE)
                m.stats += "," + std::to_string(uint32((h.stats & 4) && !(h.stats & 3) ? ITEM_MOD_SPELL_POWER : ITEM_MOD_CRIT_RATING));
        }
        if (!power.empty() && d.quality >= ITEM_QUALITY_RARE)
            if (SpellInfo const* spell = FindSpell(power, h.level))
            {
                m.spell = int32(spell->Id);
                m.trigger = ITEM_SPELLTRIGGER_ON_USE;
                m.cooldown = 90 * IN_MILLISECONDS;
            }
        m.origin = 1;
        m.hero = h.name;
        m.born = uint32(GameTime::GetGameTime().count());
        uint32 const entry = Keep(std::move(m));
        if (!entry)
            return 0;
        bool const held = before && p->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND) &&
                          p->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND)->GetEntry() == before;
        if (before && Ours(before))
            TakeFrom(p, [before](uint32 e) { return e == before; });
        Give(p, entry, 1, h.guid);
        if (held && !p->IsInCombat())   // it was in the hero's hand: there it goes back
            if (Item* now = p->GetItemByEntry(entry))
            {
                uint16 dest = 0;
                if (p->CanEquipItem(NULL_SLOT, dest, now, false) == EQUIP_ERR_OK && !p->GetItemByPos(dest))
                {
                    p->RemoveItem(now->GetBagSlot(), now->GetSlot(), true);
                    p->EquipItem(dest, now, true);
                }
            }
        return entry;
    }

    // ---- who has what -----------------------------------------------------------------------------------------

    enum Where : uint8 { NOWHERE, WORN, CARRIED, MAIL, AUCTION, GUILD, STORED, SOLD, VEILED };
    struct Census { uint32 copies = 0, worn = 0, sold = 0; std::map<std::pair<std::string, uint8>, uint32> holders; };
    using Count = std::unordered_map<uint32, Census>;
    QueryCallbackProcessor g_queries;                          // world thread
    std::deque<std::pair<ObjectGuid, std::string>> g_outbox;   // long lists go out a few lines at a time

    void Tally(Count& all, uint32 entry, uint32 count, Where where, std::string const& who)
    {
        Census& c = all[entry];
        (where == SOLD ? c.sold : c.copies) += count;
        if (where == WORN)
            c.worn += count;
        c.holders[{ who, where }] += count;
    }

    // What lies in the database, and for the people and bots in the world what they really carry: theirs is written down
    // only now and then.
    Count Counted(QueryResult rows)
    {
        Count all;
        std::unordered_set<uint32> seen, here;
        for (auto const& [guid, p] : ObjectAccessor::GetPlayers())
        {
            if (!p)
                continue;
            here.insert(p->GetGUID().GetCounter());
            auto one = [&](Item* i)
            {
                if (!i || !Ours(i->GetEntry()))
                    return;
                seen.insert(i->GetGUID().GetCounter());
                Tally(all, i->GetEntry(), i->GetCount(), i->IsEquipped() ? WORN : CARRIED, p->GetName());
            };
            for (uint8 s = EQUIPMENT_SLOT_START; s < BANK_SLOT_BAG_END; ++s)
            {
                Item* i = p->GetItemByPos(INVENTORY_SLOT_BAG_0, s);
                one(i);
                if (Bag* bag = i ? i->ToBag() : nullptr)
                    for (uint32 b = 0; b < bag->GetBagSize(); ++b)
                        one(bag->GetItemByPos(uint8(b)));
            }
        }
        if (rows)
            do
            {
                Field* f = rows->Fetch();
                uint32 const guid = f[0].Get<uint32>(), entry = f[1].Get<uint32>(), owner = f[2].Get<uint32>(), count = f[3].Get<uint32>();
                Where const where = Where(f[4].Get<uint32>());
                if (where != SOLD && (seen.count(guid) || ((where == WORN || where == CARRIED) && here.count(owner))))
                    continue;
                Tally(all, entry, count, where, f[5].Get<std::string>());
            } while (rows->NextRow());
        for (auto const& [item, r] : g_relics)
            if (r.made && Ours(r.made))
                Tally(all, r.made, 1, VEILED, "");
        return all;
    }

    void Survey(std::function<void(Count)> then)
    {
        static std::string const range = "BETWEEN " + std::to_string(FIRST_ENTRY) + " AND " + std::to_string(LAST_ENTRY);
        std::string const sql =
            "SELECT i.`guid`, i.`itemEntry`, i.`owner_guid`, i.`count`, CAST(CASE WHEN ci.`item` IS NOT NULL THEN IF(ci.`bag` = 0 AND ci.`slot` < 19, 1, 2) "
            "WHEN mi.`item_guid` IS NOT NULL THEN 3 WHEN ah.`itemguid` IS NOT NULL THEN 4 WHEN gb.`item_guid` IS NOT NULL THEN 5 ELSE 6 END AS UNSIGNED), COALESCE(c.`name`, '') "
            "FROM `item_instance` i LEFT JOIN `character_inventory` ci ON ci.`item` = i.`guid` LEFT JOIN `mail_items` mi ON mi.`item_guid` = i.`guid` "
            "LEFT JOIN `auctionhouse` ah ON ah.`itemguid` = i.`guid` LEFT JOIN `guild_bank_item` gb ON gb.`item_guid` = i.`guid` "
            "LEFT JOIN `characters` c ON c.`guid` = i.`owner_guid` WHERE i.`itemEntry` " + range + " UNION ALL " +
            (g_snapshots ? "SELECT 0, s.`item_entry`, s.`owner_guid`, s.`item_count`, 7, COALESCE(c.`name`, '') FROM `recovery_item_snapshot` s LEFT JOIN `characters` c ON c.`guid` = s.`owner_guid` WHERE s.`item_entry` " + range
                         : "SELECT 0, s.`ItemEntry`, s.`Guid`, s.`Count`, 7, COALESCE(c.`name`, '') FROM `recovery_item` s LEFT JOIN `characters` c ON c.`guid` = s.`Guid` WHERE s.`ItemEntry` " + range);
        g_queries.AddCallback(CharacterDatabase.AsyncQuery(sql).WithCallback([then = std::move(then)](QueryResult rows) { then(Counted(std::move(rows))); }));
    }

    // A find of one hero comes up for nobody else. When its last copy is sold, thrown away or burnt, it waits for some days,
    // in case it is bought back, and is then forgotten. What a recipe in somebody's book makes always stays.
    void Tidy(Count const& all)
    {
        std::unordered_set<uint32> written;
        for (auto const& [key, r] : g_recipes)
            written.insert(r.entry);
        uint32 const now = uint32(GameTime::GetGameTime().count());
        std::set<uint32> gone;
        {
            std::unique_lock lock(g_madeLock);
            for (auto& [entry, m] : g_made)
            {
                if (m.dead)
                    continue;
                auto it = all.find(entry);
                bool const kept = written.count(entry) || (it != all.end() && it->second.copies);
                uint32 const lost = kept ? 0 : m.lost ? m.lost : now;
                if (lost != m.lost)
                {
                    m.lost = lost;
                    CharacterDatabase.Execute("UPDATE `everember_item` SET `lost` = {} WHERE `entry` = {}", lost, entry);
                }
                if (g.forget && lost && now >= lost + g.forget * DAY)
                    gone.insert(entry);
            }
        }
        if (!gone.empty())
            LOG_INFO("module", "Everember: {} finds that nobody has any more are forgotten", TakeBack(gone));
    }

    // 0 a player, 1 may look, 2 may take things back: the same as for the commands
    uint32 Keeper(Player* p)
    {
        uint32 const rank = p->GetSession()->GetSecurity();
        return rank >= SEC_ADMINISTRATOR ? 2 : rank >= SEC_GAMEMASTER ? 1 : 0;
    }

    // Every made thing for the game master's window.
    void SendCensus(ObjectGuid who, Count const& all)
    {
        struct Lore { uint32 recipes = 0, known = 0, used = 0; };
        std::unordered_map<uint32, Lore> lore;
        std::unordered_map<std::string, uint32> heroes;
        for (auto const& [hero, keys] : g_known)
            for (std::string const& key : keys)
                ++heroes[key];
        for (auto const& [key, r] : g_recipes)
        {
            Lore& l = lore[r.entry];
            ++l.recipes;
            l.known = std::max(l.known, heroes[key]);
            std::istringstream parts(key);
            std::set<uint32> in;
            for (std::string part; std::getline(parts, part, '+');)
                if (uint32 const id = uint32(std::strtoul(part.c_str(), nullptr, 10)); Ours(id))
                    in.insert(id);
            for (uint32 id : in)
                ++lore[id].used;
        }
        std::vector<std::string> lines;
        {
            std::shared_lock lock(g_madeLock);
            for (auto const& [entry, m] : g_made)
            {
                if (m.dead)
                    continue;
                static Census const none;
                auto it = all.find(entry);
                Census const& c = it == all.end() ? none : it->second;
                Lore const& l = lore[entry];
                std::string holders;
                uint32 named = 0;
                for (auto const& [h, count] : c.holders)
                {
                    if (++named > 8)
                        break;
                    holders += (holders.empty() ? "" : ";") + h.first + ":" + std::to_string(h.second) + ":" + std::to_string(count);
                }
                if (named > 8)
                    holders += ";+:0:" + std::to_string(c.holders.size() - 8);
                std::ostringstream o;
                o << "GMI\t" << entry << '\t' << m.look << '\t' << m.quality << '\t' << (l.recipes ? 3 : m.origin) << '\t' << m.hero << '\t' << m.born << '\t' << m.lost << '\t'
                  << c.copies << '\t' << c.worn << '\t' << c.sold << '\t' << l.known << '\t' << l.used << '\t' << holders << '\t' << m.name;
                lines.push_back(o.str());
            }
        }
        g_outbox.emplace_back(who, "GMSTART\t" + std::to_string(lines.size()) + "\t" + std::to_string(g.forget) + "\t" + std::to_string(uint32(GameTime::GetGameTime().count())));
        for (std::string& line : lines)
            g_outbox.emplace_back(who, std::move(line));
        g_outbox.emplace_back(who, "GMEND");
    }

    // ---- wonders while worn -----------------------------------------------------------------------------------

    // Walks beside its hero, fights what the hero fights, and is gone when there is no hero.
    class CompanionAI : public CreatureAI
    {
    public:
        CompanionAI(Creature* c, ObjectGuid hero, float angle) : CreatureAI(c), _hero(hero), _angle(angle) { }

        void UpdateAI(uint32 diff) override
        {
            Player* hero = ObjectAccessor::GetPlayer(*me, _hero);
            if (!hero)
            {
                me->DespawnOrUnsummon();
                return;
            }
            if ((_look += diff) >= 500)
            {
                _look = 0;
                Unit* victim = me->GetVictim();
                if (victim && (!victim->IsAlive() || !me->IsValidAttackTarget(victim) || !hero->IsWithinDist(victim, 45.0f)))
                {
                    me->AttackStop();
                    me->CombatStop(true);
                    victim = nullptr;
                    _follows = false;
                }
                if (!victim && hero->IsInCombat())
                {
                    Unit* foe = hero->GetVictim();
                    if (!foe)
                        foe = hero->getAttackerForHelper();
                    if (foe && me->IsValidAttackTarget(foe) && hero->IsWithinDist(foe, 40.0f))
                    {
                        AttackStart(foe);
                        victim = me->GetVictim();
                        _follows = false;
                    }
                }
                if (!victim)
                {
                    if (!me->IsWithinDist(hero, 45.0f))
                    {
                        me->NearTeleportTo(hero->GetPositionX(), hero->GetPositionY(), hero->GetPositionZ(), hero->GetOrientation());
                        _follows = false;
                    }
                    if (!_follows)
                    {
                        me->GetMotionMaster()->Clear();
                        me->GetMotionMaster()->MoveFollow(hero, 2.5f, _angle);
                        _follows = true;
                    }
                    if (me->GetHealth() < me->GetMaxHealth())
                        me->ModifyHealth(int32(me->GetMaxHealth() / 20 + 1));
                }
            }
            if (me->GetVictim())
                DoMeleeAttackIfReady();
        }

        void EnterEvadeMode(EvadeReason) override
        {
            me->CombatStop(true);
            _follows = false;
        }

    private:
        ObjectGuid _hero;
        float _angle;
        uint32 _look = 0;
        bool _follows = false;
    };

    struct Worn { uint32 shape = 0; float size = 1.0f; std::map<uint32, std::pair<uint32, uint32>> pals; };   // creature -> how many, quality
    struct Shown { uint32 shape = 0; float size = 1.0f; std::map<uint32, std::vector<ObjectGuid>> pals; uint32 again = 0; };
    std::unordered_map<uint32, Shown> g_shown;   // by hero; world thread

    Worn WornBy(Player* p)
    {
        Worn w;
        for (uint8 s = EQUIPMENT_SLOT_START; s < EQUIPMENT_SLOT_END; ++s)
            if (Item* i = p->GetItemByPos(INVENTORY_SLOT_BAG_0, s); i && Ours(i->GetEntry()))
            {
                std::shared_lock lock(g_madeLock);
                auto it = g_made.find(i->GetEntry());
                if (it == g_made.end())
                    continue;
                Made const& m = it->second;
                if (m.shape) w.shape = m.shape;
                if (m.size != 1.0f) w.size = m.size;
                if (m.pal)
                {
                    auto& x = w.pals[m.pal];
                    x.first = std::min(g.companions, x.first + m.pals);
                    x.second = std::max(x.second, m.quality);
                }
            }
        return w;
    }

    Creature* Call(Player* p, uint32 entry, uint32 quality, uint32 place)
    {
        float const angle = float(M_PI) * (0.6f + 0.35f * float(place));
        float x, y, z;
        p->GetClosePoint(x, y, z, p->GetObjectSize(), 2.5f, angle);
        TempSummon* c = p->SummonCreature(entry, x, y, z, p->GetOrientation(), TEMPSUMMON_MANUAL_DESPAWN);
        if (!c)
            return nullptr;
        uint32 const level = uint32(std::max<int32>(1, int32(p->GetLevel()) - (quality >= ITEM_QUALITY_EPIC ? 0 : quality == ITEM_QUALITY_RARE ? 1 : 3)));
        c->SetOwnerGUID(p->GetGUID());
        c->SetCreatorGUID(p->GetGUID());
        c->SetFaction(p->GetFaction());
        c->ReplaceAllNpcFlags(NPCFlags(0));
        c->SetUnitFlag(UNIT_FLAG_PLAYER_CONTROLLED);
        c->SetImmuneToAll(false);
        c->SetLevel(uint8(level));
        float const worth = 0.75f + 0.12f * float(std::min<uint32>(quality, 5));   // a helper, not a second hero
        uint32 const health = uint32((30.0f + level * 14.0f + level * level * 0.9f) * worth);
        c->SetCreateHealth(health);
        c->SetMaxHealth(health);
        c->SetHealth(health);
        float const hit = (1.5f + level * 0.55f) * worth;
        c->SetBaseWeaponDamage(BASE_ATTACK, MINDAMAGE, hit * 0.8f);
        c->SetBaseWeaponDamage(BASE_ATTACK, MAXDAMAGE, hit * 1.2f);
        c->SetStatFlatModifier(UNIT_MOD_ATTACK_POWER, BASE_VALUE, 0);
        c->UpdateDamagePhysical(BASE_ATTACK);
        c->SetReactState(REACT_DEFENSIVE);
        c->AIM_Initialize(new CompanionAI(c, p->GetGUID(), angle));
        return c;
    }

    void Companions(Player* p, Worn const& w, Shown& have, uint32 now)
    {
        bool const away = p->IsMounted() || p->IsInFlight() || p->GetVehicle() || !p->IsAlive() || p->InBattleground() || p->InArena();
        for (auto list = have.pals.begin(); list != have.pals.end();)
        {
            auto want = w.pals.find(list->first);
            uint32 const many = away || want == w.pals.end() ? 0 : want->second.first;
            std::vector<ObjectGuid>& v = list->second;
            for (size_t i = v.size(); i-- > 0;)
            {
                Creature* c = ObjectAccessor::GetCreature(*p, v[i]);
                if (c && c->IsAlive() && i < many)
                    continue;
                if (c && !c->IsAlive())
                    have.again = now + 30;   // a fallen one comes back half a minute later
                if (c)
                    c->DespawnOrUnsummon(c->IsAlive() ? 0ms : 5000ms);
                v.erase(v.begin() + i);
            }
            list = v.empty() && !many ? have.pals.erase(list) : std::next(list);
        }
        if (away || now < have.again)
            return;
        uint32 place = 0;
        for (auto const& [entry, want] : w.pals)
        {
            std::vector<ObjectGuid>& v = have.pals[entry];
            while (v.size() < want.first)
            {
                Creature* c = Call(p, entry, want.second, place + uint32(v.size()));
                if (!c)
                {
                    have.again = now + 30;
                    return;
                }
                v.push_back(c->GetGUID());
            }
            place += uint32(v.size());
        }
    }

    void Wonders()
    {
        uint32 const now = uint32(GameTime::GetGameTime().count());
        for (auto const& [guid, p] : ObjectAccessor::GetPlayers())
        {
            if (!Real(p) || !p->IsInWorld() || p->IsBeingTeleported())
                continue;
            uint32 const me = p->GetGUID().GetCounter();
            Worn const w = WornBy(p);
            auto it = g_shown.find(me);
            if (it == g_shown.end())
            {
                if (!w.shape && w.size == 1.0f && w.pals.empty())
                    continue;
                it = g_shown.emplace(me, Shown()).first;
            }
            Shown& have = it->second;

            // other changes (a druid's form, a potion) come first; ours is there again when they end
            if (w.shape && !p->HasTransformAura() && p->GetShapeshiftForm() == FORM_NONE && !p->IsMounted())
            {
                if (p->GetDisplayId() != w.shape)
                    p->SetDisplayId(w.shape);
                have.shape = w.shape;
            }
            else if (!w.shape && have.shape)
            {
                if (p->GetDisplayId() == have.shape)
                    p->DeMorph();
                have.shape = 0;
            }
            if (w.size != have.size)
            {
                p->SetObjectScale(p->GetObjectScale() / have.size * w.size);
                have.size = w.size;
            }
            Companions(p, w, have, now);
            if (!have.shape && have.size == 1.0f && have.pals.empty() && w.pals.empty())
                g_shown.erase(it);
        }
    }

    // ---- notes from the map threads ------------------------------------------------------------------------------

    struct Note { enum { FOUND, OPEN, GROUP, TALK, TAKE, EMBERS, STOKE, CORES } what; ObjectGuid hero, item; uint32 creature = 0; std::string text; };
    std::mutex g_inboxLock;
    std::vector<Note> g_inbox;
    void Leave(Note n) { std::lock_guard<std::mutex> lock(g_inboxLock); if (g_inbox.size() < 4096) g_inbox.push_back(std::move(n)); }
    void LeaveCore(ObjectGuid hero, std::string story) { Leave({ Note::CORES, hero, ObjectGuid::Empty, 0, std::move(story) }); }

    void Talk(Player* p, std::string const& text)
    {
        std::istringstream in(text);
        std::string what;
        in >> what;
        if (what == "HELLO")
        {
            Send(p, std::string("HELLO\t") + (g.reliquary ? "1" : "0") + "\t" + std::to_string(ASH) + "\t" + std::to_string(MAX_ASH) + "\t" +
                std::to_string(Embers(p->GetGUID().GetCounter())) + "\t" + std::to_string(g.most) + "\t" + std::to_string(g.gentle) + "\t" + std::to_string(g.blazing) + "\t" + std::to_string(Keeper(p)));
            for (std::string const& key : g_known[p->GetGUID().GetCounter()])
                if (g_recipes.count(key))
                    SendBook(p, key);
        }
        else if (what == "GM" && Keeper(p))
        {
            // GM LIST, GM DEL <number> ...
            std::string word;
            in >> word;
            ObjectGuid const who = p->GetGUID();
            if (word == "LIST")
                Survey([who](Count all) { Tidy(all); SendCensus(who, all); });
            else if (word == "DEL" && Keeper(p) == 2)
            {
                std::set<uint32> which;
                for (uint32 entry = 0; in >> entry;)
                    if (Ours(entry))
                        which.insert(entry);
                if (which.empty())   // an empty set would mean everything
                    return;
                uint32 const count = TakeBack(which);
                LOG_INFO("module", "Everember: {} took {} made items back", p->GetName(), count);
                Send(p, "GMGONE\t" + std::to_string(count));
            }
        }
        else if (what == "LAY")
        {
            // LAY <recipe>: where in the bags its things are, in the client's own numbers
            std::string key;
            in >> key;
            if (!g_recipes.count(key) || !g_known[p->GetGUID().GetCounter()].count(key))
                return;
            std::map<ObjectGuid, uint32> used;
            std::string out;
            std::istringstream parts(key);
            for (std::string part; std::getline(parts, part, '+');)
            {
                bool found = false;
                auto one = [&](Item* i, uint32 bag, uint32 slot)
                {
                    if (found || !i || used[i->GetGUID()] >= i->GetCount() || PartOf(i->GetTemplate()) != part || WhyNot(p, i))
                        return;
                    ++used[i->GetGUID()];
                    out += "\t" + std::to_string(bag) + "\t" + std::to_string(slot);
                    found = true;
                };
                for (uint8 s = INVENTORY_SLOT_ITEM_START; s < INVENTORY_SLOT_ITEM_END; ++s)
                    one(p->GetItemByPos(INVENTORY_SLOT_BAG_0, s), 0, s - INVENTORY_SLOT_ITEM_START + 1);
                for (uint8 b = INVENTORY_SLOT_BAG_START; b < INVENTORY_SLOT_BAG_END; ++b)
                    if (Bag* bag = p->GetBagByPos(b))
                        for (uint32 s = 0; s < bag->GetBagSize(); ++s)
                            one(bag->GetItemByPos(uint8(s)), b - INVENTORY_SLOT_BAG_START + 1, s + 1);
                if (!found)
                    return Fail(p, "You do not have everything this needs.");
            }
            Send(p, "PLACES" + out);
        }
        else if (what == "BURN")
        {
            // BURN <blazing> <ash> <bag> <slot> ... in the client's own numbers
            uint32 blazing = 0, ash = 0, bag = 0, slot = 0;
            in >> blazing >> ash;
            std::vector<std::pair<uint8, uint8>> at;
            while (in >> bag >> slot && at.size() <= MAX_IN)
            {
                if (bag > 4 || !slot || slot > 40)
                    return Fail(p, "One of the things is gone.");
                at.emplace_back(bag ? uint8(INVENTORY_SLOT_BAG_START + bag - 1) : uint8(INVENTORY_SLOT_BAG_0), uint8(bag ? slot - 1 : INVENTORY_SLOT_ITEM_START + slot - 1));
            }
            Combine(p, blazing != 0, ash, at);
        }
    }

    void Work()
    {
        std::vector<Note> notes;
        std::vector<Answer> answers;
        { std::lock_guard<std::mutex> lock(g_inboxLock); notes.swap(g_inbox); }
        { std::lock_guard<std::mutex> lock(g_answerLock); answers.swap(g_answers); }
        for (Note const& n : notes)
        {
            if (n.what == Note::TAKE)   // a game master's word, maybe from the console
            {
                uint32 const count = TakeBack(n.creature ? std::set<uint32>{ n.creature } : std::set<uint32>());
                LOG_INFO("module", "Everember: {} made items taken back", count);
                if (Player* gm = ObjectAccessor::FindPlayer(n.hero))
                    Say(gm, std::to_string(count) + (count == 1 ? " item is" : " items are") + " gone, with every copy and recipe. Heroes who are away lose theirs at login; mail, auctions and guild banks are cleaned at the next start.");
                continue;
            }
            Player* p = ObjectAccessor::FindPlayer(n.hero);
            if (!p)
                continue;
            switch (n.what)
            {
                case Note::TAKE: break;
                case Note::EMBERS: SetEmbers(p, Embers(p->GetGUID().GetCounter()) + n.creature); break;
                case Note::CORES: GiveCore(p, n.text); break;
                case Note::STOKE: SetEmbers(p, n.creature); break;
                case Note::FOUND: if (Item* i = p->GetItemByGuid(n.item)) Found(p, i, n.creature); break;
                case Note::OPEN: Unveil(p, n.item); break;
                case Note::TALK: Talk(p, n.text); break;
                case Note::GROUP:
                {
                    ItemPosCountVec at;
                    if (p->CanStoreNewItem(NULL_BAG, NULL_SLOT, at, RELIC, 1) != EQUIP_ERR_OK)
                        break;
                    SendRow(p, sObjectMgr->GetItemTemplate(RELIC));
                    if (Item* i = p->StoreNewItem(at, RELIC, true))
                    {
                        p->SendNewItem(i, 1, true, false);
                        Found(p, i, n.creature);
                    }
                    break;
                }
            }
        }
        for (Answer const& a : answers)
            Answered(a);
        g_queries.ProcessReadyCallbacks();
        for (uint32 i = 0; i < 40 && !g_outbox.empty(); ++i)
        {
            if (Player* p = ObjectAccessor::FindPlayer(g_outbox.front().first))
                Send(p, g_outbox.front().second);
            g_outbox.pop_front();
        }
        uint32 const now = uint32(GameTime::GetGameTime().count());
        std::vector<uint32> late;
        for (auto const& [id, j] : g_jobs)
            if (now > j.asked + g.waitSeconds)
                late.push_back(id);
        for (uint32 id : late)
            Drop(id, "no answer in time");
    }

    void SendOwned(Player* p)
    {
        for (uint32 entry : { RELIC, ASH, CORE })
            SendRow(p, sObjectMgr->GetItemTemplate(entry));
        ItemTemplate const* last = nullptr;
        auto one = [&](Item* i) { if (i && NeedsRow(i->GetEntry())) SendRow(p, last = i->GetTemplate()); };
        for (uint8 s = EQUIPMENT_SLOT_START; s < BANK_SLOT_BAG_END; ++s)
        {
            Item* i = p->GetItemByPos(INVENTORY_SLOT_BAG_0, s);
            one(i);
            if (Bag* bag = i ? i->ToBag() : nullptr)
                for (uint32 b = 0; b < bag->GetBagSize(); ++b)
                    one(bag->GetItemByPos(uint8(b)));
        }
        if (last)
            SendRow(p, last);   // a row it already has makes the client draw its bags again
    }
}

class EveremberWorld : public WorldScript
{
public:
    EveremberWorld() : WorldScript("EveremberWorld", { WORLDHOOK_ON_AFTER_CONFIG_LOAD, WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE, WORLDHOOK_ON_STARTUP, WORLDHOOK_ON_UPDATE }) { }

    void OnAfterConfigLoad(bool) override
    {
        g.on = sConfigMgr->GetOption<bool>("Everember.Enable", true);
        g.relics = sConfigMgr->GetOption<bool>("Everember.Relics", true);
        g.reliquary = g.on && sConfigMgr->GetOption<bool>("Everember.Reliquary", true);
        g.normal = sConfigMgr->GetOption<float>("Everember.Chance.Normal", 0.7f);
        g.elite = sConfigMgr->GetOption<float>("Everember.Chance.Elite", 2.5f);
        g.rare = sConfigMgr->GetOption<float>("Everember.Chance.Rare", 15.0f);
        g.boss = sConfigMgr->GetOption<float>("Everember.Chance.Boss", 25.0f);
        g.magic[2] = sConfigMgr->GetOption<uint32>("Everember.Magic.Uncommon", 15);
        g.magic[3] = sConfigMgr->GetOption<uint32>("Everember.Magic.Rare", 45);
        g.magic[4] = sConfigMgr->GetOption<uint32>("Everember.Magic.Epic", 80);
        g.melted[2] = sConfigMgr->GetOption<uint32>("Everember.Magic.Melted.Uncommon", 35);
        g.melted[3] = sConfigMgr->GetOption<uint32>("Everember.Magic.Melted.Rare", 65);
        g.melted[4] = sConfigMgr->GetOption<uint32>("Everember.Magic.Melted.Epic", 90);
        g.companions = std::clamp<uint32>(sConfigMgr->GetOption<uint32>("Everember.Companions", 4), 1, 8);
        g.heirloom = sConfigMgr->GetOption<uint32>("Everember.Heirloom", 1);
        g.keepGear = sConfigMgr->GetOption<uint32>("Everember.Fail.KeepGear", 2);
        g.failGentle = std::min<uint32>(sConfigMgr->GetOption<uint32>("Everember.Fail.Gentle", 20), 100);
        g.failBlazing = std::min<uint32>(sConfigMgr->GetOption<uint32>("Everember.Fail.Blazing", 35), 100);
        g.gentle = sConfigMgr->GetOption<uint32>("Everember.Fire.Gentle", 10);
        g.blazing = sConfigMgr->GetOption<uint32>("Everember.Fire.Blazing", 30);
        g.most = std::max<uint32>({ 1, g.gentle, g.blazing, sConfigMgr->GetOption<uint32>("Everember.Fire.Most", 500) });
        g.begin = std::min(g.most, sConfigMgr->GetOption<uint32>("Everember.Fire.Begin", 50));
        g.ember = sConfigMgr->GetOption<float>("Everember.Embers.Chance", 17.0f);
        g.emberElite = sConfigMgr->GetOption<uint32>("Everember.Embers.Elite", 2);
        g.emberRare = sConfigMgr->GetOption<uint32>("Everember.Embers.Rare", 5);
        g.emberBoss = sConfigMgr->GetOption<uint32>("Everember.Embers.Boss", 10);
        g.emberDungeon = sConfigMgr->GetOption<float>("Everember.Embers.Dungeon.Chance", 10.0f);
        g.emberDungeonBoss = sConfigMgr->GetOption<uint32>("Everember.Embers.Dungeon.Boss", 5);
        g.coreNormal = sConfigMgr->GetOption<float>("Everember.Core.Normal", 0.01f);
        g.coreElite = sConfigMgr->GetOption<float>("Everember.Core.Elite", 0.1f);
        g.coreRare = sConfigMgr->GetOption<float>("Everember.Core.Rare", 1.0f);
        g.coreBoss = sConfigMgr->GetOption<float>("Everember.Core.Boss", 2.0f);
        g.coreSaga = sConfigMgr->GetOption<bool>("Everember.Core.Saga", true);
        g.perMinute = sConfigMgr->GetOption<uint32>("Everember.PerMinute", 6);
        g.forget = std::min<uint32>(sConfigMgr->GetOption<uint32>("Everember.Forget.Days", 14), 3650);
        g.tone = sConfigMgr->GetOption<std::string>("Everember.Tone", "a dry, dark sense of humour now and then");
    }

    // Before the realm looks at any item, and even when the module is switched off: an item without a template is deleted at login.
    void OnLoadCustomDatabaseTable() override
    {
        LoadMade();
        g_before = LocalLevelScaling::ScaledItemTemplateOwner.load();
        LocalLevelScaling::ScaledItemTemplateOwner.store(&Resolve);
        CharacterDatabase.Execute("DELETE FROM `everember_core` WHERE `item` NOT IN (SELECT `guid` FROM `item_instance`)");
        if (QueryResult r = CharacterDatabase.Query("SELECT `item`, `story` FROM `everember_core`"))
            do g_cores[(*r)[0].Get<uint32>()] = (*r)[1].Get<std::string>(); while (r->NextRow());
        CharacterDatabase.Execute("DELETE FROM `everember_relic` WHERE `item` NOT IN (SELECT `guid` FROM `item_instance`)");
        if (QueryResult r = CharacterDatabase.Query("SELECT `item`, `creature`, `zone`, `made` FROM `everember_relic`"))
            do { Relic& x = g_relics[(*r)[0].Get<uint32>()]; x.creature = (*r)[1].Get<uint32>(); x.zone = (*r)[2].Get<uint32>(); x.made = (*r)[3].Get<uint32>(); } while (r->NextRow());
        if (QueryResult r = CharacterDatabase.Query("SELECT `recipe`, `entry`, `count`, `finder`, `finder_name`, `ingredients` FROM `everember_recipe`"))
            do
            {
                Recipe& x = g_recipes[(*r)[0].Get<std::string>()];
                x.entry = (*r)[1].Get<uint32>(); x.count = (*r)[2].Get<uint8>(); x.finder = (*r)[3].Get<uint32>();
                x.by = (*r)[4].Get<std::string>(); x.text = (*r)[5].Get<std::string>();
            } while (r->NextRow());
        if (QueryResult r = CharacterDatabase.Query("SELECT `guid`, `embers` FROM `everember_fire`"))
            do g_fire[(*r)[0].Get<uint32>()] = (*r)[1].Get<uint32>(); while (r->NextRow());
        if (QueryResult r = CharacterDatabase.Query("SELECT `guid`, `recipe` FROM `everember_known`"))
            do g_known[(*r)[0].Get<uint32>()].insert((*r)[1].Get<std::string>()); while (r->NextRow());
    }

    void OnStartup() override
    {
        if (g.on)
        {
            Index();
            SagaWeapon::Forge() = ForgeSaga;
            SagaWeapon::Kind() = SagaKindWord;
        }
        CoaChatBridge::Listeners().push_back(SagaEnded);
    }

    void OnUpdate(uint32 diff) override
    {
        if (!g.on)
            return;
        Work();
        if ((_wonders += diff) >= 1000)
        {
            _wonders = 0;
            Wonders();
        }
        if ((_tidy += diff) >= 6 * HOUR * IN_MILLISECONDS)
        {
            _tidy = 0;
            Survey([](Count all) { Tidy(all); });
        }
    }

private:
    uint32 _wonders = 0, _tidy = (6 * HOUR - 2 * MINUTE) * IN_MILLISECONDS;   // the first time two minutes after the start
};

class EveremberPlayer : public PlayerScript
{
public:
    EveremberPlayer() : PlayerScript("EveremberPlayer", { PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_SEND_INITIAL_PACKETS_BEFORE_ADD_TO_MAP, PLAYERHOOK_ON_LOOT_ITEM, PLAYERHOOK_ON_STORE_NEW_ITEM, PLAYERHOOK_ON_BEFORE_OPEN_ITEM, PLAYERHOOK_ON_BEFORE_SEND_CHAT_MESSAGE }) { }

    // Before the client makes its first item: bags drawn without these rows show question marks until something moves.
    void OnPlayerSendInitialPacketsBeforeAddToMap(Player* p, WorldPacket&) override
    {
        if (Real(p))
            SendOwned(p);
    }

    void OnPlayerLogin(Player* p) override
    {
        if (!Real(p))
            return;
        g_shown.erase(p->GetGUID().GetCounter());
        TakeFrom(p, Dead);
        SendOwned(p);
    }

    void OnPlayerStoreNewItem(Player* p, Item* item, uint32) override
    {
        if (item && Real(p) && p->IsInWorld() && NeedsRow(item->GetEntry()))
            SendRow(p, item->GetTemplate());
    }

    void OnPlayerLootItem(Player* p, Item* item, uint32, ObjectGuid from) override
    {
        if (item && item->GetEntry() == RELIC && Real(p) && from.IsCreatureOrVehicle())
            Leave({ Note::FOUND, p->GetGUID(), item->GetGUID(), from.GetEntry(), "" });
    }

    bool OnPlayerBeforeOpenItem(Player* p, Item* item) override
    {
        if (!item || item->GetEntry() != RELIC)
            return true;
        // The client has locked the thing and waits for its loot window; until it hears that there is none, it loots
        // nothing else, corpses included.
        p->SendEquipError(EQUIP_ERR_NONE, item, nullptr);
        p->SendLootRelease(item->GetGUID());
        Leave({ Note::OPEN, p->GetGUID(), item->GetGUID(), 0, "" });
        return false;
    }

    void OnPlayerBeforeSendChatMessage(Player* p, uint32& type, uint32& lang, std::string& msg) override
    {
        if (p && lang == LANG_ADDON && type == CHAT_MSG_WHISPER && msg.compare(0, 6, "EVR\tQ~") == 0 && Real(p))
            Leave({ Note::TALK, p->GetGUID(), ObjectGuid::Empty, 0, msg.substr(6, 200) });
    }
};

class EveremberDeaths : public UnitScript
{
public:
    EveremberDeaths() : UnitScript("EveremberDeaths", true, { UNITHOOK_ON_UNIT_DEATH }) { }

    // Whoever may loot the body has earned its embers, whatever struck the last blow. The player hooks for a kill know
    // only the player, his pet and his totem: the undead of a Necromancer and every other guardian left nothing.
    void OnUnitDeath(Unit* unit, Unit* killer) override
    {
        Creature* c = unit ? unit->ToCreature() : nullptr;
        if (!c || !g.on || !g.reliquary)
            return;
        Player* p = c->GetLootRecipient();
        if (!p || !p->IsInMap(c))
        {
            p = nullptr;
            if (Group* group = c->GetLootRecipientGroup())
                for (GroupReference* r = group->GetFirstMember(); r && !p; r = r->next())
                    if (Player* m = r->GetSource(); m && m->IsInMap(c))
                        p = m;
        }
        if (!p && killer)
            p = killer->GetCharmerOrOwnerPlayerOrPlayerItself();
        Glow(p, c);
    }

private:
    // What the dead leave goes straight into the fire of every person who was there; bots may strike the last blow.
    static void Glow(Player* p, Creature* c)
    {
        if (!g.on || !g.reliquary || !p || !c || c->IsPet() || c->IsSummon())
            return;
        CreatureTemplate const* t = c->GetCreatureTemplate();
        if (t->type == CREATURE_TYPE_CRITTER || t->type == CREATURE_TYPE_TOTEM || t->type == CREATURE_TYPE_NON_COMBAT_PET)
            return;
        uint32 const rank = RankAt(c);
        bool const dungeon = c->GetMap()->IsDungeon(), raid = c->GetMap()->IsRaid();
        auto one = [&](Player* m)
        {
            if (!Real(m) || !m->IsInMap(c) || !m->IsAtLootRewardDistance(c) || c->GetLevel() + 9 < m->GetLevel())
                return;
            uint32 const n = !(g.gentle || g.blazing) ? 0 : rank == 3 ? (dungeon && !raid ? g.emberDungeonBoss : g.emberBoss) : rank == 2 ? g.emberRare : rank == 1 ? g.emberElite :
                roll_chance_f(dungeon ? g.emberDungeon : g.ember) ? 1 : 0;
            if (roll_chance_f(rank == 3 ? g.coreBoss : rank == 2 ? g.coreRare : rank == 1 ? g.coreElite : g.coreNormal))
            {
                AreaTableEntry const* a = sAreaTableStore.LookupEntry(c->GetZoneId());
                Leave({ Note::CORES, m->GetGUID(), ObjectGuid::Empty, 0, "It lay in the ashes of " + t->Name + (t->SubName.empty() ? "" : " <" + t->SubName + ">") +
                    (a ? std::string(", in ") + a->area_name[0] : std::string()) + ", slain by " + m->GetName() + "." });
            }
            if (n)
                Leave({ Note::EMBERS, m->GetGUID(), ObjectGuid::Empty, n, "" });
        };
        if (Group* group = p->GetGroup())
        {
            for (GroupReference* r = group->GetFirstMember(); r; r = r->next())
                if (Player* m = r->GetSource())
                    one(m);
        }
        else
            one(p);
    }
};

class EveremberLoot : public MiscScript
{
public:
    EveremberLoot() : MiscScript("EveremberLoot", { MISCHOOK_ON_AFTER_LOOT_TEMPLATE_PROCESS }) { }

    void OnAfterLootTemplateProcess(Loot* loot, LootTemplate const*, LootStore const& store, Player* owner, bool, bool, uint16) override
    {
        if (!g.on || !g.relics || !loot || &store != &LootTemplates_Creature || !Real(owner) || !loot->sourceWorldObjectGUID.IsCreatureOrVehicle())
            return;
        uint32 const entry = loot->sourceWorldObjectGUID.GetEntry();
        CreatureTemplate const* c = sObjectMgr->GetCreatureTemplate(entry);
        Creature const* body = owner->GetMap()->GetCreature(loot->sourceWorldObjectGUID);
        if (!c || !body || c->type == CREATURE_TYPE_CRITTER || c->type == CREATURE_TYPE_TOTEM || c->type == CREATURE_TYPE_NON_COMBAT_PET ||
            body->GetLevel() + 9 < owner->GetLevel())   // no farming what is far below
            return;
        uint32 const rank = RankAt(body);
        if (!roll_chance_f(rank == 3 ? g.boss : rank == 2 ? g.rare : rank == 1 ? g.elite : g.normal))
            return;
        if (Group* group = owner->GetGroup())
        {
            // bots would roll for it: in a group it goes straight to one of the people who were there
            std::vector<ObjectGuid> people;
            for (GroupReference* r = group->GetFirstMember(); r; r = r->next())
                if (Player* m = r->GetSource(); Real(m) && m->IsInMap(body) && m->IsAtLootRewardDistance(body))
                    people.push_back(m->GetGUID());
            if (!people.empty())
                Leave({ Note::GROUP, people[urand(0, uint32(people.size()) - 1)], ObjectGuid::Empty, entry, "" });
            return;
        }
        loot->AddItem(LootStoreItem(RELIC, 0, 100.0f, false, 1, 0, 1, 1));
    }
};

class EveremberServer : public ServerScript
{
public:
    EveremberServer() : ServerScript("EveremberServer", { SERVERHOOK_CAN_PACKET_SEND }) { }

    // whoever asks what such an item is (a link, a trade, another hero's sword) gets its row first
    bool CanPacketSend(WorldSession* session, WorldPacket const& packet) override
    {
        if (packet.GetOpcode() == SMSG_ITEM_QUERY_SINGLE_RESPONSE && packet.size() >= 4 && session && !session->IsBot())
            if (Player* p = session->GetPlayer(); p && p->IsInWorld())
                if (uint32 const entry = packet.read<uint32>(0); NeedsRow(entry))
                    if (ItemTemplate const* t = sObjectMgr->GetItemTemplate(entry))
                        SendRow(p, t);
        return true;
    }
};

using namespace Acore::ChatCommands;

// A command may run inside a map update: whatever touches other heroes only leaves a note.
class EveremberCommands : public CommandScript
{
public:
    EveremberCommands() : CommandScript("EveremberCommands") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable const sub =
        {
            { "find",    Find,    SEC_GAMEMASTER,    Console::Yes },
            { "info",    Info,    SEC_GAMEMASTER,    Console::Yes },
            { "delete",  Delete,  SEC_ADMINISTRATOR, Console::Yes },
            { "reset",   Reset,   SEC_ADMINISTRATOR, Console::Yes },
            { "relic",   Relics,  SEC_GAMEMASTER,    Console::No },
            { "core",    Cores,   SEC_GAMEMASTER,    Console::No },
            { "embers",  Stoke,   SEC_GAMEMASTER,    Console::No },
        };
        static ChatCommandTable const all = { { "everember", sub } };
        return all;
    }

    // .everember find <part of the name>: the newest twenty, or those with these letters
    static bool Find(ChatHandler* h, Tail text)
    {
        std::string want(text);
        std::transform(want.begin(), want.end(), want.begin(), ::tolower);
        std::vector<std::pair<uint32, std::string>> hits;
        {
            std::shared_lock lock(g_madeLock);
            for (auto const& [entry, m] : g_made)
            {
                std::string low = m.name;
                std::transform(low.begin(), low.end(), low.begin(), ::tolower);
                if (!m.dead && low.find(want) != std::string::npos)
                    hits.emplace_back(entry, m.name);
            }
        }
        std::sort(hits.rbegin(), hits.rend());
        h->PSendSysMessage("Everember: {} items{}", hits.size(), hits.size() > 20 ? ", the newest twenty:" : ":");
        for (size_t i = 0; i < hits.size() && i < 20; ++i)
            h->PSendSysMessage("{}  |cffffffff|Hitem:{}:0:0:0:0:0:0:0:0|h[{}]|h|r", hits[i].first, hits[i].first, hits[i].second);
        return true;
    }

    // the number, or a shift-clicked link
    static uint32 EntryOf(std::string_view text)
    {
        std::string s(text);
        if (size_t const at = s.find("Hitem:"); at != std::string::npos)
            s = s.substr(at + 6);
        return uint32(std::strtoul(s.c_str(), nullptr, 10));
    }

    static ObjectGuid Asker(ChatHandler* h) { return h->GetSession() && h->GetSession()->GetPlayer() ? h->GetSession()->GetPlayer()->GetGUID() : ObjectGuid::Empty; }

    static bool Info(ChatHandler* h, Tail text)
    {
        uint32 const entry = EntryOf(text);
        std::shared_lock lock(g_madeLock);
        auto it = g_made.find(entry);
        if (it == g_made.end())
        {
            h->SendSysMessage("Everember: no such item. .everember find <name>, or shift-click it into the line.");
            return true;
        }
        Made const& m = it->second;
        ItemTemplate const* donor = sObjectMgr->GetItemTemplate(m.donor);
        ItemTemplate const* look = sObjectMgr->GetItemTemplate(m.look);
        h->PSendSysMessage("{} {}{}: numbers of {} ({}) x{:.2f}, looks of {}, spell {}, shape {}, companion {} x{}, size {}, stats {}", m.entry, m.name, m.dead ? " (taken back)" : "",
            donor ? donor->Name1 : "?", m.donor, m.boost, look ? look->Name1 : "?", m.spell, m.shape, m.pal, m.pals, m.size, m.stats.empty() ? std::string("as its model") : m.stats);
        for (auto const& [key, r] : g_recipes)
            if (r.entry == entry)
                h->PSendSysMessage("Recipe: {} (found by {})", r.text, r.by);
        return true;
    }

    static bool Delete(ChatHandler* h, Tail text)
    {
        uint32 const entry = EntryOf(text);
        if (!Ours(entry) || !MadeTemplate(entry) || Dead(entry))
            h->SendSysMessage("Everember: no such item. .everember find <name>, or shift-click it into the line.");
        else
            Leave({ Note::TAKE, Asker(h), ObjectGuid::Empty, entry, "" });
        return true;
    }

    static bool Reset(ChatHandler* h, Tail text)
    {
        if (std::string(text) != "confirm")
        {
            h->SendSysMessage("Everember: this takes EVERY made item and EVERY invented dish from EVERY hero and forgets all their recipes. If you are sure: .everember reset confirm");
            return true;
        }
        Leave({ Note::TAKE, Asker(h), ObjectGuid::Empty, 0, "" });
        for (CraftLink::ResetFn const& also : CraftLink::Resets())   // the dishes of mod-hearthcraft
            also();
        return true;
    }

    // .everember embers 200: so many in the fire of the selected hero, or in your own
    static bool Stoke(ChatHandler* h, uint32 count)
    {
        Player* p = h->getSelectedPlayerOrSelf();
        if (!Real(p))
            h->SendSysMessage("Everember: only people keep a fire.");
        else
        {
            Leave({ Note::STOKE, p->GetGUID(), ObjectGuid::Empty, std::min(count, g.most), "" });
            h->PSendSysMessage("Everember: {} embers for {}.", std::min(count, g.most), p->GetName());
        }
        return true;
    }

    // .everember core: a core of the selected creature, or of nothing in particular
    static bool Cores(ChatHandler* h)
    {
        Creature* c = h->getSelectedCreature();
        Player* p = h->GetSession()->GetPlayer();
        Leave({ Note::CORES, p->GetGUID(), ObjectGuid::Empty, 0, c ? "It lay in the ashes of " + c->GetName() + ", slain by " + p->GetName() + "." : std::string() });
        return true;
    }

    // .everember relic: a veiled relic of the selected creature, to try it out
    static bool Relics(ChatHandler* h)
    {
        Creature* c = h->getSelectedCreature();
        Player* p = h->GetSession()->GetPlayer();
        if (!c)
            h->SendSysMessage("Everember: select a creature first; the relic will be from it.");
        else
            Leave({ Note::GROUP, p->GetGUID(), ObjectGuid::Empty, c->GetEntry(), "" });
        return true;
    }
};

void AddSC_everember()
{
    new EveremberCommands();
    new EveremberWorld();
    new EveremberPlayer();
    new EveremberDeaths();
    new EveremberLoot();
    new EveremberServer();
}
