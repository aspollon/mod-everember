-- Everember: the items that were made, the relics not yet unveiled, the recipes and who knows them.
CREATE TABLE IF NOT EXISTS `everember_item` (
  `entry` INT UNSIGNED NOT NULL,
  `donor` INT UNSIGNED NOT NULL COMMENT 'item_template whose numbers it has',
  `look` INT UNSIGNED NOT NULL COMMENT 'item_template whose looks it has',
  `quality` TINYINT UNSIGNED NOT NULL,
  `boost` FLOAT NOT NULL DEFAULT 1,
  `sell` INT UNSIGNED NOT NULL DEFAULT 0,
  `spell` INT NOT NULL DEFAULT 0,
  `trigger` TINYINT UNSIGNED NOT NULL DEFAULT 0,
  `cooldown` INT UNSIGNED NOT NULL DEFAULT 0,
  `ppm` FLOAT NOT NULL DEFAULT 0,
  `shape` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'display its wearer takes',
  `pal` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'creature that walks with its wearer',
  `pals` TINYINT UNSIGNED NOT NULL DEFAULT 0,
  `size` FLOAT NOT NULL DEFAULT 1,
  `stats` VARCHAR(40) NOT NULL DEFAULT '' COMMENT 'ITEM_MOD numbers, then | and the cursed one',
  `name` VARCHAR(80) NOT NULL,
  `line` VARCHAR(500) NOT NULL,
  `dead` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'taken back; the row stays so that its number is never used again',
  PRIMARY KEY (`entry`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `everember_relic` (
  `item` INT UNSIGNED NOT NULL,
  `creature` INT UNSIGNED NOT NULL,
  `zone` INT UNSIGNED NOT NULL DEFAULT 0,
  `made` INT UNSIGNED NOT NULL DEFAULT 0,
  PRIMARY KEY (`item`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `everember_recipe` (
  `recipe` VARCHAR(120) NOT NULL,
  `entry` INT UNSIGNED NOT NULL,
  `count` TINYINT UNSIGNED NOT NULL DEFAULT 1,
  `finder` INT UNSIGNED NOT NULL DEFAULT 0,
  `finder_name` VARCHAR(24) NOT NULL DEFAULT '',
  `ingredients` VARCHAR(400) NOT NULL DEFAULT '',
  PRIMARY KEY (`recipe`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `everember_known` (
  `guid` INT UNSIGNED NOT NULL,
  `recipe` VARCHAR(120) NOT NULL,
  PRIMARY KEY (`guid`, `recipe`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `everember_fire` (
  `guid` INT UNSIGNED NOT NULL,
  `embers` INT UNSIGNED NOT NULL DEFAULT 0,
  PRIMARY KEY (`guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
