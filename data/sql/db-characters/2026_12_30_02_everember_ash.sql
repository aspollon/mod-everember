-- Combinations that only gave ash are open again: a failed attempt closes no recipe.
DELETE FROM `everember_known` WHERE `recipe` IN (SELECT `recipe` FROM `everember_recipe` WHERE `entry` = 9907001);
DELETE FROM `everember_recipe` WHERE `entry` = 9907001;
