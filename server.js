/*
 * Kineticka Dlazdice - localhost dashboard server
 *
 * Flow: Arduino Nano demo -> ESP8266 -> HiveMQ MQTT -> this server -> web.
 * MySQL is optional. The web still works from in-memory MQTT data when DB is off.
 */

const path = require('path');
require('dotenv').config({ path: path.join(__dirname, '.env') });

const express = require('express');
const cors = require('cors');
const mqtt = require('mqtt');
const mysql = require('mysql2/promise');

const PORT = Number.parseInt(process.env.PORT || '3000', 10);
const MQTT_URL = process.env.MQTT_URL || 'mqtt://localhost:1883';
const MQTT_USER = process.env.MQTT_USER || '';
const MQTT_PASS = process.env.MQTT_PASS || '';
const MQTT_TOPIC_DATA = process.env.MQTT_TOPIC_DATA || 'dlazdice/data';
const MQTT_TOPIC_STATUS = process.env.MQTT_TOPIC_STATUS || 'dlazdice/status';

const DB_CONFIG = {
  host: process.env.DB_HOST || 'localhost',
  port: Number.parseInt(process.env.DB_PORT || '3306', 10),
  user: process.env.DB_USER || 'root',
  password: process.env.DB_PASS || '',
  database: process.env.DB_NAME || 'kineticka_dlazdice',
  waitForConnections: true,
  connectionLimit: 10,
  timezone: '+00:00',
};

let db = null;
let mqttClient = null;
let mqttConnected = false;
let lastStatus = null;
let latest = null;
const history = [];

function toNumber(value, fallback = 0) {
  const number = Number(value);
  return Number.isFinite(number) ? number : fallback;
}

function normalizePayload(payload) {
  return {
    steps: Math.max(0, Math.trunc(toNumber(payload.steps))),
    energy_wh: toNumber(payload.energy_wh ?? payload.energy),
    voltage_v: toNumber(payload.voltage_v ?? payload.voltage),
    current_ma: toNumber(payload.current_ma ?? payload.current),
    lux: toNumber(payload.lux),
    led_on: payload.led_on === true || payload.led_on === 1 || payload.led_on === '1' || payload.led === true || payload.led === 1 || payload.led === '1' ? 1 : 0,
    recorded_at: new Date().toISOString(),
  };
}

async function initDb() {
  try {
    db = mysql.createPool(DB_CONFIG);
    const connection = await db.getConnection();
    connection.release();
    console.log('[DB] pripojeno');
  } catch (error) {
    db = null;
    console.warn('[DB] vypnuto, web pojede z MQTT pameti:', error.message);
  }
}

async function rememberMeasurement(row, source = 'mqtt') {
  latest = { ...row, source };
  history.unshift(latest);
  if (history.length > 1000) history.pop();

  if (!db) return;

  try {
    await db.execute(
      `INSERT INTO measurements (steps, energy_wh, voltage_v, current_ma, lux, led_on)
       VALUES (?, ?, ?, ?, ?, ?)`,
      [row.steps, row.energy_wh, row.voltage_v, row.current_ma, row.lux, row.led_on]
    );
  } catch (error) {
    console.warn('[DB] nepodarilo se ulozit mereni:', error.message);
  }
}

function initMqtt() {
  const options = {
    clientId: `web_server_${Date.now().toString(16)}`,
    clean: true,
    reconnectPeriod: 3000,
    connectTimeout: 15000,
  };

  if (MQTT_USER) {
    options.username = MQTT_USER;
    options.password = MQTT_PASS;
  }

  console.log(`[MQTT] pripojuji ${MQTT_URL}`);
  mqttClient = mqtt.connect(MQTT_URL, options);

  mqttClient.on('connect', () => {
    mqttConnected = true;
    console.log('[MQTT] pripojeno');
    mqttClient.subscribe([MQTT_TOPIC_DATA, MQTT_TOPIC_STATUS], { qos: 1 }, (error) => {
      if (error) console.error('[MQTT] subscribe chyba:', error.message);
      else console.log(`[MQTT] posloucham ${MQTT_TOPIC_DATA}`);
    });
  });

  mqttClient.on('message', async (topic, buffer) => {
    const text = buffer.toString();

    if (topic === MQTT_TOPIC_STATUS) {
      lastStatus = { value: text, recorded_at: new Date().toISOString() };
      console.log(`[MQTT] status ${text}`);
      return;
    }

    if (topic !== MQTT_TOPIC_DATA) return;

    try {
      const parsed = JSON.parse(text);
      const row = normalizePayload(parsed);
      await rememberMeasurement(row, 'mqtt');
      console.log(`[MQTT] data kroky=${row.steps} Wh=${row.energy_wh.toFixed(5)} lux=${row.lux}`);
    } catch (error) {
      console.warn('[MQTT] spatny JSON:', text);
    }
  });

  mqttClient.on('close', () => {
    mqttConnected = false;
  });
  mqttClient.on('reconnect', () => console.log('[MQTT] znovu pripojuji...'));
  mqttClient.on('error', (error) => console.error('[MQTT] chyba:', error.message));
}

function groupWeekFromMemory() {
  const since = Date.now() - 7 * 24 * 60 * 60 * 1000;
  const days = new Map();

  for (const row of history) {
    const timestamp = new Date(row.recorded_at).getTime();
    if (!Number.isFinite(timestamp) || timestamp < since) continue;

    const day = new Date(row.recorded_at).toISOString().slice(0, 10);
    const item = days.get(day) || { day, steps: 0, energy_wh: 0, lux_total: 0, count: 0 };
    item.steps = Math.max(item.steps, row.steps);
    item.energy_wh = Math.max(item.energy_wh, row.energy_wh);
    item.lux_total += row.lux;
    item.count += 1;
    days.set(day, item);
  }

  return [...days.values()]
    .map((item) => ({
      day: item.day,
      steps: item.steps,
      energy_wh: item.energy_wh,
      avg_lux: item.count ? Math.round((item.lux_total / item.count) * 10) / 10 : 0,
    }))
    .sort((a, b) => a.day.localeCompare(b.day));
}

async function getDbLatest() {
  if (!db) return null;
  const [rows] = await db.execute(
    `SELECT steps, energy_wh, voltage_v, current_ma, lux, led_on, recorded_at
     FROM measurements
     ORDER BY recorded_at DESC
     LIMIT 1`
  );
  return rows[0] || null;
}

function initWeb() {
  const app = express();
  app.use(cors());
  app.use(express.json());
  app.use(express.static(__dirname, { index: false }));

  app.get('/api/status', (req, res) => {
    res.json({
      mqtt_connected: mqttConnected,
      mqtt_url: MQTT_URL.replace(/:\/\/.*@/, '://'),
      data_topic: MQTT_TOPIC_DATA,
      status_topic: MQTT_TOPIC_STATUS,
      last_status: lastStatus,
      has_latest: Boolean(latest),
      memory_records: history.length,
      db_enabled: Boolean(db),
    });
  });

  app.get('/api/latest', async (req, res) => {
    if (latest) return res.json(latest);

    try {
      const row = await getDbLatest();
      return res.json(row || {});
    } catch (error) {
      return res.json({});
    }
  });

  app.get('/api/week', async (req, res) => {
    if (history.length) return res.json(groupWeekFromMemory());

    if (!db) return res.json([]);

    try {
      const [rows] = await db.execute(
        `SELECT DATE(recorded_at) AS day,
                MAX(steps) AS steps,
                MAX(energy_wh) AS energy_wh,
                ROUND(AVG(lux), 1) AS avg_lux
         FROM measurements
         WHERE recorded_at >= DATE_SUB(CURDATE(), INTERVAL 7 DAY)
         GROUP BY DATE(recorded_at)
         ORDER BY day ASC`
      );
      return res.json(rows);
    } catch (error) {
      return res.json([]);
    }
  });

  app.get('/api/history', (req, res) => {
    const limit = Math.min(Number.parseInt(req.query.limit || '50', 10), 500);
    res.json(history.slice(0, limit));
  });

  app.get('/api/stats', (req, res) => {
    res.json({
      total_steps: latest?.steps || 0,
      total_energy_wh: latest?.energy_wh || 0,
      record_count: history.length,
      mqtt_connected: mqttConnected,
    });
  });

  app.get('/api/test', async (req, res) => {
    const row = normalizePayload({
      steps: latest ? latest.steps + 1 : 1,
      energy: latest ? latest.energy_wh + 0.00015 : 0.00015,
      voltage: 3.82,
      current: 42.5,
      lux: 25,
      led: 1,
    });
    await rememberMeasurement(row, 'test');
    res.json(row);
  });

  app.get('/', (req, res) => {
    res.sendFile(path.join(__dirname, 'kineticke-dlazdice.html'));
  });

  const server = app.listen(PORT, () => {
    console.log(`[WEB] otevri http://localhost:${PORT}`);
  });

  server.on('error', (error) => {
    if (error.code === 'EADDRINUSE') {
      console.error(`[WEB] port ${PORT} je obsazeny. Ukonci stary node server, nebo zmen PORT v .env.`);
      process.exitCode = 1;
      return;
    }
    console.error('[WEB] chyba:', error.message);
  });
}

(async () => {
  await initDb();
  initMqtt();
  initWeb();
})();


