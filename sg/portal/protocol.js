export const EPD_UUID = '62750001-d828-918d-fb46-b6c11c675aec';
export const COMMAND_UUID = EPD_UUID.replace('0001-', '0002-');
export const VERSION_UUID = EPD_UUID.replace('0001-', '0003-');
export const CAPABILITY_UUID = EPD_UUID.replace('0001-', '0004-');
export const TIME_ZONE = 'Asia/Singapore';
export const FORECAST_DAYS = 7;

const daySeconds = 86400;
const singaporeOffsetSeconds = 8 * 3600;
const sgDateFormatter = new Intl.DateTimeFormat('en-CA', {
  timeZone: TIME_ZONE, year: 'numeric', month: '2-digit', day: '2-digit',
});

export function singaporeDate(now = new Date()) {
  const parts = Object.fromEntries(sgDateFormatter.formatToParts(now).map(({type, value}) => [type, value]));
  return `${parts.year}-${parts.month}-${parts.day}`;
}

export function epochCalendarDay(value) {
  if (typeof value !== 'string' || !/^\d{4}-\d{2}-\d{2}$/.test(value)) return null;
  const ms = Date.parse(value + 'T00:00:00Z');
  if (!Number.isFinite(ms) || new Date(ms).toISOString().slice(0, 10) !== value) return null;
  return ms / 1000 / daySeconds;
}

export function daysUntil(date, now = new Date()) {
  const target = epochCalendarDay(date);
  return target === null ? null : target - epochCalendarDay(singaporeDate(now));
}

function putUint32(target, offset, value) {
  new DataView(target.buffer).setUint32(offset, value);
}

export function clockPacket(now, mode) {
  if (![1, 2].includes(mode)) throw new Error('Choose clock or calendar mode.');
  const packet = new Uint8Array([0x20, 0, 0, 0, 0, 8, mode]);
  putUint32(packet, 1, Math.floor(now.getTime() / 1000));
  return packet;
}

export function countdownPackets(date, {width, height, bitmap}, maxBytes = 256) {
  const day = epochCalendarDay(date);
  if (day === null || day <= 0 || day * daySeconds > 0xffffffff) throw new Error('Choose a valid target date.');
  if (!Number.isInteger(width) || !Number.isInteger(height) || width < 1 || width > 255 || height < 1 ||
      height > 255 || bitmap.length !== Math.ceil(width / 8) * height || bitmap.length > maxBytes) {
    throw new Error('The countdown title is too large.');
  }
  const firstData = bitmap.slice(0, 12);
  const first = new Uint8Array([0x22, 0, 0, 0, 0, 0, width, height, ...firstData]);
  putUint32(first, 2, day * daySeconds);
  const packets = [first];
  for (let start = firstData.length; start < bitmap.length; start += 18) {
    packets.push(new Uint8Array([0x22, 1, ...bitmap.slice(start, start + 18)]));
  }
  return packets;
}

export function forecastPacket(firstDate, probabilities, temperature = null) {
  const day = epochCalendarDay(firstDate);
  if (!Number.isInteger(day) || day < 1 || day > 65535 || ![3, FORECAST_DAYS].includes(probabilities.length) ||
      !probabilities.every(p => p === null || (Number.isInteger(p) && p >= 0 && p <= 100))) {
    throw new Error('The weather service returned invalid forecast data.');
  }
  const packet = new Uint8Array(3 + probabilities.length + (temperature ? 5 : 0));
  packet.set([0x24, day >> 8, day & 255, ...probabilities.map(p => p ?? 255)]);
  if (temperature) {
    const {celsius, localTimestamp} = temperature;
    if (probabilities.length !== FORECAST_DAYS || !Number.isInteger(celsius) || celsius < -40 || celsius > 60 ||
        !Number.isInteger(localTimestamp) || Math.floor(localTimestamp / daySeconds) !== day) {
      throw new Error('The weather service returned invalid temperature data.');
    }
    packet[3 + FORECAST_DAYS] = celsius;
    putUint32(packet, 4 + FORECAST_DAYS, localTimestamp);
  }
  return packet;
}

export function parseTemperature(payload, now = new Date()) {
  const value = payload?.current?.temperature_2m;
  const time = payload?.current?.time;
  if (payload?.timezone !== TIME_ZONE || payload?.current_units?.temperature_2m !== '°C' ||
      !Number.isFinite(value) || value < -40 || value > 60 ||
      !/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}$/.test(time ?? '') ||
      time.slice(0, 10) !== singaporeDate(now)) return null;
  const seconds = Date.parse(time + '+08:00') / 1000;
  const age = now.getTime() / 1000 - seconds;
  if (!Number.isFinite(age) || age < -900 || age > 3 * 3600) return null;
  return {celsius: Math.round(value), localTimestamp: seconds + singaporeOffsetSeconds};
}

export function parseForecast(payload, now = new Date()) {
  const dates = payload?.daily?.time;
  const values = payload?.daily?.precipitation_probability_max;
  const today = singaporeDate(now);
  const firstDay = epochCalendarDay(today);
  if (!Array.isArray(dates) || !Array.isArray(values) || payload.timezone !== TIME_ZONE) {
    throw new Error('Singapore forecast is unavailable.');
  }
  const rows = Array.from({length: FORECAST_DAYS}, (_, index) => {
    const day = new Date((firstDay + index) * daySeconds * 1000).toISOString().slice(0, 10);
    const value = values[dates.indexOf(day)];
    return {date: day, probability: Number.isInteger(value) && value >= 0 && value <= 100 ? value : null};
  });
  if (rows[0].probability === null) throw new Error('Today’s Singapore forecast is unavailable.');
  return rows;
}
