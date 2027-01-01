-- Where a made thing came from, who made it and when, and since when nobody has a copy of it.
SET @has = (SELECT COUNT(*) FROM information_schema.columns WHERE table_schema = DATABASE() AND table_name = 'everember_item' AND column_name = 'born');
SET @q = IF(@has = 0, 'ALTER TABLE `everember_item` ADD COLUMN `origin` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT \'1 relic, 2 reliquary, 0 not known\', ADD COLUMN `hero` VARCHAR(24) NOT NULL DEFAULT \'\', ADD COLUMN `born` INT UNSIGNED NOT NULL DEFAULT 0, ADD COLUMN `lost` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT \'since when no copy exists; 0: there is one, or nobody has looked\'', 'DO 0');
PREPARE s FROM @q; EXECUTE s; DEALLOCATE PREPARE s;
UPDATE `everember_item` i JOIN `everember_recipe` r ON r.`entry` = i.`entry` SET i.`origin` = 2, i.`hero` = r.`finder_name` WHERE i.`origin` = 0;
