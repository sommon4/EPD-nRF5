import {
  EPD_UUID, COMMAND_UUID, VERSION_UUID, CAPABILITY_UUID, TIME_ZONE, FORECAST_DAYS, singaporeDate, epochCalendarDay, daysUntil,
  clockPacket, countdownPackets, forecastPacket, parseForecast, parseTemperature,
} from './protocol.js';

const byId = id => document.getElementById(id);
const connect = byId('connect');
const disconnect = byId('disconnect');
const syncClock = byId('sync-clock');
const sendEvent = byId('send-event');
const clearEvent = byId('clear-event');
const sendForecast = byId('send-forecast');
const previewForecast = byId('preview-forecast');
const eventTitle = byId('event-title');
const eventDate = byId('event-date');
const mode = byId('mode');
const deviceStatus = byId('device-status');
const eventStatus = byId('event-status');
const weatherStatus = byId('weather-status');

const weatherUrl = 'https://api.open-meteo.com/v1/forecast?' + new URLSearchParams({
  latitude: '1.3521', longitude: '103.8198', forecast_days: String(FORECAST_DAYS),
  daily: 'precipitation_probability_max', current: 'temperature_2m', temperature_unit: 'celsius', timezone: TIME_ZONE,
});
const shortDate = new Intl.DateTimeFormat('en-SG', {timeZone: TIME_ZONE, dateStyle: 'medium'});
const forecastDate = new Intl.DateTimeFormat('en-GB', {
  timeZone: TIME_ZONE, weekday: 'short', day: 'numeric', month: 'short',
});
const clockFormatter = new Intl.DateTimeFormat('en-GB', {
  timeZone: TIME_ZONE, hour: '2-digit', minute: '2-digit', hourCycle: 'h23',
});

let connection = null;
let busy = false;
let forecast = [];
let temperature = null;
let forecastDisplayDate;

try {
  const saved = JSON.parse(localStorage.getItem('epd-clock-event') || '{}');
  eventTitle.value = typeof saved.title === 'string' ? saved.title.slice(0, 24) : '';
  eventDate.value = typeof saved.date === 'string' ? saved.date : '';
} catch {
  // The controls remain usable if a browser blocks storage.
}

function rememberEvent() {
  try {
    localStorage.setItem('epd-clock-event', JSON.stringify({title: eventTitle.value, date: eventDate.value}));
  } catch {
    // Local storage is optional.
  }
}

function renderPreview() {
  const now = new Date();
  const today = singaporeDate(now);
  eventDate.min = today;
  byId('preview-date').textContent = shortDate.format(now);
  byId('preview-clock').textContent = clockFormatter.format(now);
  byId('preview-temperature').textContent = temperature ? `SG ${temperature.celsius}°C` : 'SG temp —';
  byId('preview-event-title').textContent = eventTitle.value.trim() || 'Countdown';
  const days = daysUntil(eventDate.value, now);
  byId('preview-event-days').textContent = days === null ? 'Set a date' :
    days < 0 ? 'Date passed' : days === 0 ? 'Today' : `${days} ${days === 1 ? 'day' : 'days'}`;
  const todayRain = forecast.find(row => row.date === today)?.probability;
  byId('preview-rain').textContent = Number.isInteger(todayRain) ? `${todayRain}% chance` : '—';
}

function setControls() {
  const connected = Boolean(connection);
  connect.disabled = busy || connected || !navigator.bluetooth;
  disconnect.disabled = busy;
  disconnect.hidden = !connected;
  syncClock.disabled = busy || !connected;
  sendEvent.disabled = clearEvent.disabled = busy || !connection?.countdown;
  sendForecast.disabled = busy || !connection?.weather;
  previewForecast.disabled = busy;
  byId('connection-pill').dataset.connected = String(connected);
  byId('connection-label').textContent = connected ? 'Connected' : busy && !connection ? 'Working…' : 'Disconnected';
}

async function action(status, pending, work) {
  if (busy) return;
  busy = true;
  setControls();
  status.textContent = pending;
  try {
    status.textContent = await work();
  } catch (error) {
    status.textContent = error.name === 'NotFoundError' ? 'No clock selected. Check that it is on and nearby.' :
      error.message || 'The request failed. Try reconnecting.';
  } finally {
    busy = false;
    setControls();
  }
}

function resetConnection() {
  connection = null;
  byId('device-info').textContent = 'Use Chrome on a computer within Bluetooth range of the clock. Close any other clock controller before connecting.';
  eventStatus.textContent = 'The clock counts calendar days in Singapore time.';
  weatherStatus.textContent = 'Sending weather requires the Singapore English firmware.';
  deviceStatus.textContent = 'Clock disconnected. Reconnect to send changes.';
  setControls();
}

function readText(value) {
  return new TextDecoder().decode(value).replace(/\0+$/, '');
}

connect.addEventListener('click', () => action(deviceStatus, 'Looking for the clock…', async () => {
  const device = await navigator.bluetooth.requestDevice({
    filters: [{namePrefix: 'NRF_EPD_'}, {services: [EPD_UUID]}],
    optionalServices: [EPD_UUID],
  });
  try {
    const server = await device.gatt.connect();
    const service = await server.getPrimaryService(EPD_UUID);
    const command = await service.getCharacteristic(COMMAND_UUID);
    const versionValue = await (await service.getCharacteristic(VERSION_UUID)).readValue();
    const version = versionValue.byteLength === 1 ?
      '0x' + versionValue.getUint8(0).toString(16) : readText(versionValue);
    // macOS can retain the pre-update service list. The existing version
    // characteristic can identify our firmware even when the new UUID is cached out.
    let profile = /^SG[23][A-Z]?-nrf52811$/.test(version) ? version.slice(0, 3) : '';
    if (!profile) {
      try {
        const capability = await service.getCharacteristic(CAPABILITY_UUID);
        profile = readText(await capability.readValue());
      } catch (error) {
        if (error.name !== 'NotFoundError') throw error;
      }
    }
    const weather = profile === 'SG3' || profile === 'SG2' ? FORECAST_DAYS : profile === 'SG1' ? 3 : 0;
    const countdown = weather || version === 'v1.10-nrf52811';
    // SG3T and later firmware shows the countdown title 1:1 and accepts up to 1024 bytes.
    const largeTitle = /^SG3[T-Z]-nrf52811$/.test(version);
    connection = {device, command, weather, countdown, largeTitle, outdoorTemperature: profile === 'SG3'};
    device.addEventListener('gattserverdisconnected', resetConnection, {once: true});
    byId('device-info').textContent = `${device.name} · ${weather ? 'Singapore English firmware' : 'Firmware ' + version}`;
    eventStatus.textContent = countdown ? 'Send an event name and date. The clock updates the number each day.' :
      'This firmware version does not have verified countdown support.';
    if (!weather) weatherStatus.textContent = 'Preview is available here. Sending rain requires the Singapore English firmware.';
    else if (connection.outdoorTemperature)
      weatherStatus.textContent = 'Send Singapore’s outdoor temperature and seven days of rain forecasts.';
    else weatherStatus.textContent = `This clock can store ${weather} days of rain forecasts.`;
    return 'Connected over Bluetooth.';
  } catch (error) {
    if (device.gatt.connected) device.gatt.disconnect();
    throw error;
  }
}));

disconnect.addEventListener('click', () => connection?.device.gatt.disconnect());

async function sendPackets(packets) {
  const active = connection;
  if (!active) throw new Error('Connect the clock first.');
  for (const packet of packets) {
    if (active !== connection || !active.device.gatt.connected) {
      throw new Error('The clock disconnected. Reconnect and send the settings again.');
    }
    await active.command.writeValueWithResponse(packet);
  }
}

syncClock.addEventListener('click', () => action(deviceStatus, 'Sending Singapore time…', async () => {
  await sendPackets([clockPacket(new Date(), Number(mode.value))]);
  return 'Time and mode sent. Allow the e-paper screen to refresh.';
}));

function titleBitmap(title, large = false) {
  const canvas = document.createElement('canvas');
  const context = canvas.getContext('2d', {willReadFrequently: true});
  let fontSize, width, height;
  if (large) {
    // Largest bold size (24 down to 16 px) that fits 214 px without squeezing.
    const maxWidth = 214;
    for (fontSize = 24; fontSize > 16; fontSize -= 2) {
      context.font = `bold ${fontSize}px Arial, sans-serif`;
      if (Math.ceil(context.measureText(title).width) + 2 <= maxWidth) break;
    }
    context.font = `bold ${fontSize}px Arial, sans-serif`;
    width = Math.min(maxWidth, Math.ceil(context.measureText(title).width) + 2);
    height = fontSize + 4;
  } else {
    fontSize = Array.from(title).length > 16 ? 10 : 12;
    context.font = `bold ${fontSize}px Arial, sans-serif`;
    width = Math.min(104, Math.ceil(context.measureText(title).width) + 2);
    height = fontSize + 3;
  }
  const font = `bold ${fontSize}px Arial, sans-serif`;
  canvas.width = width;
  canvas.height = height;
  context.font = font;
  context.fillStyle = '#fff';
  context.fillRect(0, 0, width, height);
  context.fillStyle = '#000';
  context.textBaseline = 'middle';
  context.fillText(title, 1, height / 2, width - 2);
  const {data} = context.getImageData(0, 0, width, height);
  const stride = Math.ceil(width / 8);
  const bitmap = new Uint8Array(stride * height);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      if (data[(y * width + x) * 4] < 128) bitmap[y * stride + (x >> 3)] |= 0x80 >> (x & 7);
    }
  }
  return {width, height, bitmap};
}

byId('event-form').addEventListener('submit', event => {
  event.preventDefault();
  action(eventStatus, 'Sending countdown…', async () => {
    if (!connection?.countdown) throw new Error('Connect a clock with countdown support first.');
    const title = eventTitle.value.trim();
    if (!title) throw new Error('Enter an event name.');
    await sendPackets(countdownPackets(eventDate.value, titleBitmap(title, connection.largeTitle),
        connection.largeTitle ? 1024 : 256));
    return 'Countdown sent. The clock will update it on the next clock refresh.';
  });
});

clearEvent.addEventListener('click', () => action(eventStatus, 'Clearing the clock’s event…', async () => {
  if (!connection?.countdown) throw new Error('Connect a clock with countdown support first.');
  await sendPackets([new Uint8Array([0x22, 255])]);
  return 'Clear command sent. Your draft on this page is still available.';
}));

function renderForecast() {
  const grid = byId('forecast-grid');
  forecastDisplayDate = singaporeDate();
  const day = epochCalendarDay(forecastDisplayDate);
  const cells = Array.from({length: FORECAST_DAYS}, (_, index) => {
    const cell = document.createElement('div');
    const caption = document.createElement('span');
    const value = document.createElement('strong');
    const date = new Date((day + index) * 86400000);
    caption.textContent = index === 0 ? 'Today' : index === 1 ? 'Tomorrow' : forecastDate.format(date);
    const probability = forecast.find(row => row.date === date.toISOString().slice(0, 10))?.probability;
    value.textContent = Number.isInteger(probability) ? `${probability}%` : '—';
    cell.append(caption, value);
    return cell;
  });
  grid.replaceChildren(...cells);
  renderPreview();
}

async function fetchForecast() {
  const response = await fetch(weatherUrl, {signal: AbortSignal.timeout(12000)});
  if (!response.ok) throw new Error('Couldn’t load the weather forecast. Try again shortly.');
  const payload = await response.json();
  forecast = parseForecast(payload);
  temperature = parseTemperature(payload);
  renderForecast();
  return forecast;
}

previewForecast.addEventListener('click', () => action(weatherStatus, 'Fetching Singapore’s forecast…', async () => {
  await fetchForecast();
  return connection?.weather ? 'Weather ready. Use Fetch & send weather to update the clock.' : 'Weather preview updated.';
}));

sendForecast.addEventListener('click', () => action(weatherStatus, 'Fetching and sending the forecast…', async () => {
  if (!connection?.weather) throw new Error('The clock needs the Singapore English firmware to display rain.');
  const rows = await fetchForecast();
  const days = connection?.weather;
  if (!days) throw new Error('The clock disconnected. Reconnect and try again.');
  const reading = connection.outdoorTemperature ? temperature : null;
  await sendPackets([forecastPacket(rows[0].date, rows.slice(0, days).map(row => row.probability), reading)]);
  return reading ? `Outdoor temperature (${reading.celsius}°C) and ${days}-day rain forecast sent.` :
    `${days}-day rain forecast sent.`;
}));

for (const input of [eventTitle, eventDate]) {
  input.addEventListener('input', () => {
    rememberEvent();
    renderPreview();
  });
}

renderForecast();
setControls();
if (!navigator.bluetooth) deviceStatus.textContent = 'Open this page in Chrome over HTTPS to use Bluetooth.';
fetchForecast().catch(() => {
  if (!busy && forecast.length === 0) weatherStatus.textContent = 'Forecast preview is unavailable. Use Refresh preview to retry.';
});
window.setInterval(() => {
  if (forecastDisplayDate !== singaporeDate()) renderForecast();
  else renderPreview();
}, 10_000);
