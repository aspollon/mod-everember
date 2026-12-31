-- The Everember Core: the rarest thing, for the reliquary.
DELETE FROM `item_template` WHERE `entry` = 9907002;
INSERT INTO `item_template` (`entry`, `class`, `subclass`, `SoundOverrideSubclass`, `name`, `displayid`, `Quality`, `Flags`, `BuyCount`, `BuyPrice`, `SellPrice`, `InventoryType`, `AllowableClass`, `AllowableRace`, `ItemLevel`, `RequiredLevel`, `maxcount`, `stackable`, `bonding`, `description`, `Material`) VALUES
(9907002, 15, 0, -1, 'Everember Core', 28840, 4, 0, 1, 0, 0, 0, -1, -1, 1, 0, 0, 1, 1, 'It has not forgotten. Lay it into the reliquary with something worthy of it.', 4);
