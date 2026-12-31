-- What each Everember Core remembers.
CREATE TABLE IF NOT EXISTS `everember_core` (
  `item` INT UNSIGNED NOT NULL,
  `story` TEXT NOT NULL,
  PRIMARY KEY (`item`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
