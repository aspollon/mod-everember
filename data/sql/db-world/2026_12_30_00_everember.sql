-- The veiled relic (opened with a right-click) and the ash that feeds the reliquary's blazing flame.
DELETE FROM `item_template` WHERE `entry` IN (9907000, 9907001);
INSERT INTO `item_template` (`entry`, `class`, `subclass`, `SoundOverrideSubclass`, `name`, `displayid`, `Quality`, `Flags`, `BuyCount`, `BuyPrice`, `SellPrice`, `InventoryType`, `AllowableClass`, `AllowableRace`, `ItemLevel`, `RequiredLevel`, `maxcount`, `stackable`, `bonding`, `description`, `Material`) VALUES
(9907000, 15, 0, -1, 'Veiled Relic', 12736, 2, 4, 1, 0, 0, 0, -1, -1, 1, 0, 0, 1, 1, 'Something under the ash is still warm. It remembers who carried it.', 4),
(9907001, 15, 0, -1, 'Everember Ash', 8560, 1, 0, 1, 0, 0, 0, -1, -1, 1, 0, 0, 200, 0, 'The embers were not impressed. Feed it to a blazing flame for better odds.', 4);

-- never handed out (the module steps in first), but the core wants a table behind everything that opens
DELETE FROM `item_loot_template` WHERE `Entry` = 9907000;
INSERT INTO `item_loot_template` (`Entry`, `Item`, `Reference`, `Chance`, `QuestRequired`, `LootMode`, `GroupId`, `MinCount`, `MaxCount`, `Comment`) VALUES
(9907000, 9907001, 0, 100, 0, 1, 0, 1, 1, 'Veiled Relic - Everember Ash');
