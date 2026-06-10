-- Kinetická Dlaždice — MySQL schéma
-- Spuštění: mysql -u root -p < schema.sql

CREATE DATABASE IF NOT EXISTS kineticka_dlazdice
  CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;

USE kineticka_dlazdice;

-- ── Hlavní tabulka měření ────────────────────────────────────────────────────
CREATE TABLE IF NOT EXISTS measurements (
  id          BIGINT UNSIGNED AUTO_INCREMENT PRIMARY KEY,
  recorded_at DATETIME        NOT NULL DEFAULT CURRENT_TIMESTAMP,
  steps       BIGINT UNSIGNED NOT NULL DEFAULT 0,
  energy_wh   DECIMAL(10,4)   NOT NULL DEFAULT 0.0000,  -- kumulativní Wh
  voltage_v   DECIMAL(5,2)    NOT NULL DEFAULT 0.00,
  current_ma  DECIMAL(7,1)    NOT NULL DEFAULT 0.0,
  lux         DECIMAL(8,1)    NOT NULL DEFAULT 0.0,
  led_on      TINYINT(1)      NOT NULL DEFAULT 0,
  INDEX idx_recorded (recorded_at)
) ENGINE=InnoDB;

-- ── Denní agregáty (plní se plánovačem/triggerem) ───────────────────────────
CREATE TABLE IF NOT EXISTS daily_summary (
  id              INT UNSIGNED AUTO_INCREMENT PRIMARY KEY,
  day             DATE        NOT NULL UNIQUE,
  steps_total     BIGINT UNSIGNED NOT NULL DEFAULT 0,
  energy_total_wh DECIMAL(10,4)   NOT NULL DEFAULT 0.0000,
  avg_lux         DECIMAL(8,1)    NOT NULL DEFAULT 0.0,
  max_voltage     DECIMAL(5,2)    NOT NULL DEFAULT 0.00,
  INDEX idx_day (day)
) ENGINE=InnoDB;

-- ── View: poslední měření ────────────────────────────────────────────────────
CREATE OR REPLACE VIEW latest_measurement AS
  SELECT * FROM measurements
  ORDER BY recorded_at DESC
  LIMIT 1;

-- ── View: posledních 7 dní kroků ─────────────────────────────────────────────
CREATE OR REPLACE VIEW steps_last_7_days AS
  SELECT
    DATE(recorded_at)                    AS day,
    MAX(steps)                           AS steps_total,
    MAX(energy_wh)                       AS energy_total_wh,
    ROUND(AVG(lux), 1)                   AS avg_lux
  FROM measurements
  WHERE recorded_at >= DATE_SUB(CURDATE(), INTERVAL 7 DAY)
  GROUP BY DATE(recorded_at)
  ORDER BY day ASC;

-- ── Trigger: automatická denní agregace ─────────────────────────────────────
DELIMITER $$

CREATE TRIGGER after_measurement_insert
AFTER INSERT ON measurements
FOR EACH ROW
BEGIN
  INSERT INTO daily_summary (day, steps_total, energy_total_wh, avg_lux, max_voltage)
  SELECT
    DATE(NEW.recorded_at),
    MAX(steps),
    MAX(energy_wh),
    ROUND(AVG(lux), 1),
    MAX(voltage_v)
  FROM measurements
  WHERE DATE(recorded_at) = DATE(NEW.recorded_at)
  ON DUPLICATE KEY UPDATE
    steps_total     = VALUES(steps_total),
    energy_total_wh = VALUES(energy_total_wh),
    avg_lux         = VALUES(avg_lux),
    max_voltage     = VALUES(max_voltage);
END$$

DELIMITER ;

-- ── Uživatel pro aplikaci (bezpečnost) ──────────────────────────────────────
-- Spusťte pokud chcete odděleného DB uživatele:
-- CREATE USER 'dlazdice_app'@'localhost' IDENTIFIED BY 'silne_heslo_zde';
-- GRANT SELECT, INSERT ON kineticka_dlazdice.* TO 'dlazdice_app'@'localhost';
-- FLUSH PRIVILEGES;
