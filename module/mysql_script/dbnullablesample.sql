-- oi-mysql-history-v1 [{"columns":[{"name":"iZone","sql":"INT UNSIGNED","seq":0,"type":"uint32_t","json":false,"auto":false},{"name":"iId","sql":"INT UNSIGNED","seq":1,"type":"uint32_t","json":false,"auto":false},{"name":"sName","sql":"VARCHAR(40)","seq":2,"type":"std::string","json":false,"auto":false,"nullable":true},{"name":"iCount","sql":"INT","seq":3,"type":"int32_t","json":false,"auto":false,"nullable":true},{"name":"vTags","sql":"LONGTEXT","seq":4,"type":"std::vector<int32_t>","json":true,"auto":false,"nullable":true}],"primary":["iZone","iId"],"indexes":{}}]
-- oi-mysql-sha256 d05461e9f0735973f6ab08e30b931fd063c423a68cbbeeade9fb61b34cc1f5a1
-- Import into the target database with mysql. Keep this file under version control.
CREATE TABLE IF NOT EXISTS `dbnullablesample` (
    `iZone` INT UNSIGNED NOT NULL,
    `iId` INT UNSIGNED NOT NULL,
    `sName` VARCHAR(40) NULL,
    `iCount` INT NULL,
    `vTags` LONGTEXT NULL,
    PRIMARY KEY (`iZone`, `iId`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- Validate existing definitions before executing any ALTER.
DROP TEMPORARY TABLE IF EXISTS _oi_expected_columns;
CREATE TEMPORARY TABLE _oi_expected_columns (name VARBINARY(64) PRIMARY KEY, sql_type VARCHAR(64), auto_id BOOL);
INSERT INTO _oi_expected_columns VALUES
    ('iZone', 'int unsigned', 0),
    ('iId', 'int unsigned', 0),
    ('sName', 'varchar(40)', 0),
    ('iCount', 'int', 0),
    ('vTags', 'longtext', 0);
SET @oi_error = (SELECT CONCAT('column ', c.COLUMN_NAME, ' differs from protocol')
    FROM information_schema.COLUMNS c LEFT JOIN _oi_expected_columns e ON e.name = BINARY c.COLUMN_NAME
    WHERE c.TABLE_SCHEMA = DATABASE() AND c.TABLE_NAME = 'dbnullablesample'
      AND (e.name IS NULL OR e.sql_type <> c.COLUMN_TYPE OR c.IS_NULLABLE <> IF(e.name IN ('sName', 'iCount', 'vTags'), 'YES', 'NO')
           OR (e.auto_id AND c.EXTRA <> 'auto_increment')
           OR (NOT e.auto_id AND c.EXTRA NOT IN ('', 'DEFAULT_GENERATED'))) LIMIT 1);
DROP TEMPORARY TABLE _oi_expected_columns;
SET @oi_error = COALESCE(@oi_error, IF(EXISTS (SELECT 1 FROM information_schema.TABLES WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'dbnullablesample' AND (TABLE_TYPE <> 'BASE TABLE' OR ENGINE <> 'InnoDB')), 'expected an InnoDB table', NULL));
SET @oi_error = COALESCE(@oi_error, (SELECT CONCAT('column ', COLUMN_NAME, ' expects utf8mb4, found ', CHARACTER_SET_NAME)
    FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'dbnullablesample' AND CHARACTER_SET_NAME <> 'utf8mb4' LIMIT 1));
SET @oi_error = COALESCE(@oi_error, (SELECT CONCAT('expected utf8mb4 table default, found ', TABLE_COLLATION)
    FROM information_schema.TABLES WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'dbnullablesample' AND SUBSTRING_INDEX(TABLE_COLLATION, '_', 1) <> 'utf8mb4' LIMIT 1));
SET @oi_error = COALESCE(@oi_error, IF(NOT EXISTS (SELECT 1 FROM information_schema.STATISTICS WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'dbnullablesample' AND INDEX_NAME = 'PRIMARY') OR EXISTS (SELECT 1 FROM information_schema.STATISTICS WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'dbnullablesample' AND INDEX_NAME = 'PRIMARY' GROUP BY INDEX_NAME
        HAVING COUNT(*) <> 2 OR SUM(CASE WHEN ((SEQ_IN_INDEX = 1 AND BINARY COLUMN_NAME = 'iZone') OR (SEQ_IN_INDEX = 2 AND BINARY COLUMN_NAME = 'iId')) AND NON_UNIQUE = 0
            AND SUB_PART IS NULL AND COLLATION = 'A' AND INDEX_TYPE = 'BTREE' AND IS_VISIBLE = 'YES'
            THEN 1 ELSE 0 END) <> 2), 'primary key differs from protocol', NULL));
SELECT CONCAT('dbnullablesample: ', @oi_error, '. Back up and rebuild the table manually.') AS migration_error WHERE @oi_error IS NOT NULL;
DROP TEMPORARY TABLE IF EXISTS _oi_migration_guard;
CREATE TEMPORARY TABLE _oi_migration_guard (issue VARCHAR(255), CHECK (issue IS NULL));
INSERT INTO _oi_migration_guard VALUES (@oi_error);
DROP TEMPORARY TABLE _oi_migration_guard;

-- Accumulate missing columns and indexes across versions, then apply one atomic InnoDB ALTER.
SET @oi_changes = NULL;
-- v1: columns [iZone, iId, sName, iCount, vTags], indexes []
SET @oi_changes = IF(EXISTS (SELECT 1 FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'dbnullablesample' AND COLUMN_NAME = 'sName'),
    @oi_changes, CONCAT_WS(', ', @oi_changes, 'ADD COLUMN `sName` VARCHAR(40) NULL AFTER `iId`'));
SET @oi_changes = IF(EXISTS (SELECT 1 FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'dbnullablesample' AND COLUMN_NAME = 'iCount'),
    @oi_changes, CONCAT_WS(', ', @oi_changes, 'ADD COLUMN `iCount` INT NULL AFTER `sName`'));
SET @oi_changes = IF(EXISTS (SELECT 1 FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'dbnullablesample' AND COLUMN_NAME = 'vTags'),
    @oi_changes, CONCAT_WS(', ', @oi_changes, 'ADD COLUMN `vTags` LONGTEXT NULL AFTER `iCount`'));
SET @oi_sql = IF(@oi_error IS NULL AND @oi_changes IS NOT NULL,
    CONCAT('ALTER TABLE `dbnullablesample` ', @oi_changes), 'DO 0');
PREPARE oi_migration FROM @oi_sql;
EXECUTE oi_migration;
DEALLOCATE PREPARE oi_migration;
