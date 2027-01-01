# AutoHouse | A House Management Mod for Mewgenics

[简体中文](README.md) · **English**

Once you have a hundred cats at home, cleaning rooms, choosing kittens, pairing up parents, and rearranging furniture can take longer than the adventure itself. And good luck remembering which cat has the last mutation you need for that perfect litter.

AutoHouse takes care of the daily chores so you can spend more time breeding your favorite cats, trying out skill combinations, and putting together your next party.

**You decide which cats to raise and who goes adventuring. Leave the housekeeping to AutoHouse.**

Windows x64 · Targets Steam build `27561992`. Back up your saves before first use. Management and inheritance options are off by default. Start with a snapshot preview in Studio.

[Daily care](#daily) · [Breeding](#breeding) · [Furniture](#furniture) · [Adventures](#expedition) · [Favorites](#collection) · [Inheritance options](#enhancements)

<a id="daily"></a>

## 🧹 Daily care

When you return home, AutoHouse checks each room. You choose whether it cleans up poop, removes dead cats, and helps you decide which newborn kittens and visiting strays to keep.

Population control starts off. You can preview reductions against a target. Automatic live disposal is disabled. A cat with modest stats can still be worth keeping if it carries a rare mutation or has a role in a breeding plan. Injured cats and kittens get time to recover or grow up before AutoHouse evaluates them again.

## 🏠 Room assignments and outcrossing

Give each room a purpose, such as breeding, introducing new blood, encouraging mutations or fights, or caring for injured cats. You can also keep entire rooms under your own control.

AutoHouse considers each cat’s stats, ancestry, and heritable traits alongside room conditions. Roommates matter too, since other cats can affect the odds of a particular pairing. Before moving anyone, AutoHouse simulates the next few nights. If a new arrangement offers little benefit, it favors leaving everyone where they are.

As your cats become more closely related, AutoHouse looks for less closely related mates or suitable strays to bring in fresh blood while preserving the traits you’ve worked for.

<a id="breeding"></a>

## 🧬 Breeding toward a goal

You can work on several breeding goals at once. One line might aim for 7s in all seven base stats, another for mutations that suit a melee fighter, and a third for a favorite combination of active and passive abilities.

When the traits you want are spread across several cats, AutoHouse can plan across generations. Say you want three mutations on one cat. You might start by breeding a kitten with two of them. Once it grows up, it can pair with a cat carrying the third.

**The cat that’s one trait short might be the most important one to keep.** AutoHouse protects these intermediate generations and adjusts the plan based on which kittens actually stay in your house.

## 🐣 Keeping kittens and preserving rare traits

The current build uses house size and population to set a shared kitten quota. Kittens are drawn at random. Kittens from exempt rooms participate in the same draw and can also stay if they miss the quota.

AutoHouse estimates both the odds of getting the traits you want and the chances that the kitten stays. It can then adjust room assignments or move a Bottle Cap to the room that would benefit most from lifting the kitten limit.

You can also see how many cats are still able to pass on each target ability or mutation. When only a few breeding cats carry a trait, AutoHouse gives them extra protection so you’re less likely to lose it.

<a id="furniture"></a>

## 🪑 Furniture layouts

AutoHouse plans around each room’s purpose, population, furniture effects, and available space. It can pick items from storage, swap furniture between rooms, and stack pieces to improve Comfort and Stimulation in breeding rooms while keeping an eye on overall Appeal and set bonuses.

Lock your favorite pieces to preserve a corner you’ve decorated by hand.


<a id="expedition"></a>

## ⚔️ Choosing your party

In Studio, generate the candidate list and open the expedition picker. Filter by age, stats, abilities, mutations, injuries, and disorders. With gathering enabled, bring your selected cats to the box and drag your picks inside by hand. Canceling sends back only the cats still outside from this gathering. You choose when to leave.

AutoHouse checks the whole party for breeding risks as you select cats. If you take the only two carriers of a rare mutation and lose them both, the trait may disappear. Adventures do not advance the night. Cats that return safely and remain eligible can breed that same night.

Class choices, skill combinations, and battle tactics are yours to explore.

## 🛡️ Coming home and retiring

Compare each cat before gathering, on its first return to a room, and today. Check changes in abilities, mutations, and disorders, along with new or worsening injuries. Going on an adventure does not heal injuries by itself. Specific in-game events may affect them. A cat can also return when you cancel a trip, so the report leaves the cause open.

Choose what comes next for each returning cat.

- **Keep for house defense.** Keep a trusted veteran for the next House Boss fight. Confirm when the fight ends and choose what happens next.
- **Keep for breeding.** Keep a cat with valuable abilities or mutations. The game determines breeding eligibility. You review the cat again once a replacement is available.
- **Resume automatic care.** Apply your usual house rules.
- **Mark as a favorite.** Keep a companion who’s been with you through it all.

<a id="collection"></a>

## ⭐ Favorites and manual protection

Some cats you just want to keep. Maybe one has a Steam friend’s name. Maybe it’s a special story cat, your first cat with all 7s, or the one who got you through the final boss.

Click the star and leave a note to remember them by. **Until you remove the star, AutoHouse will never automatically discard that cat or clean up its remains.** You’ll get a notification when a favorite’s death is first confirmed. After you read it, the cat will still be marked as deceased in your favorites list.

Favoriting a cat and locking its room assignment are separate choices. You can let a favorite move between rooms and breed as usual, or give it a permanent home in one room.

<a id="enhancements"></a>

## 🎛️ Optional inheritance settings

If you enjoy the game’s original inheritance rules, you can use house management and breeding plans on their own. If you’d rather spend fewer generations chasing a particular combination, try any of these options. **All three are independent and off by default.**

| Option | Effect |
|---|---|
| Favor higher stats | For each of the seven base stats, the kitten inherits the higher of the parents’ two values. |
| Favor target abilities | When ability inheritance occurs, give priority to selected abilities held by a parent. |
| Preserve target mutations | Retain selected mutations on the parents’ corresponding body parts whenever possible. |

A parent still needs to carry the ability or mutation you’re aiming for.

---

Raise a cat with all 7s and your dream combination of traits, manage several bloodlines at once, or simply fill the house with cats you love. It’s up to you.

## Build from source

This repository contains AutoHouse 0.7.0 source code. On Windows x64, install Visual Studio 2022 with Desktop development with C++, the Windows SDK, CMake 3.25+, Git, Python 3.11+ and PowerShell 7.5+. Run these commands from the repository root.

```powershell
pwsh -File tools/Sync-Dependencies.ps1
pwsh -File tools/Build.ps1
```

Build output goes to `build/autohouse/Release`. Building does not install the mod. Back up your saves and check the game build before use. Please remove account details, personal paths and save data from bug reports.

[Third-party notices](THIRD_PARTY_NOTICES.md)
