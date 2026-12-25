// Clay configuration - handles settings UI automatically
var Clay = require('@rebble/clay');
var clayConfig = require('./config');
var clay = new Clay(clayConfig);

// Import message keys
var MessageKeys = require('message_keys');
console.log('MessageKeys loaded: ' + JSON.stringify(MessageKeys));

// Global settings state - initialize from localStorage on app load
var globalSettings = {};
try {
  var stored = localStorage.getItem('clay-settings');
  if (stored) {
    globalSettings = JSON.parse(stored);
  }
} catch (err) {
  console.log('Failed to load settings from localStorage: ' + err);
}

// Helpers to read settings regardless of Clay storage shape
function getBool(settings, key, defaultValue) {
  var v = settings && settings[key];
  if (v && typeof v === 'object' && v !== null && 'value' in v) {
    v = v.value;
  }
  if (v === undefined || v === null) return defaultValue;
  if (typeof v === 'string') {
    var lower = v.toLowerCase();
    if (lower === 'true') return true;
    if (lower === 'false') return false;
  }
  return !!v;
}

// True when the user has actually saved a value for this setting. Used to
// avoid overwriting the watch's persisted value with a phone-side default
// (e.g. after the phone's localStorage has been cleared).
function hasSetting(settings, key) {
  return !!settings && settings[key] !== undefined && settings[key] !== null;
}

// Messages to the watch go out one at a time: values that arrive while one is
// on its way are merged into the next, and failed ones are retried.
var MAX_SEND_RETRIES = 3;
var pendingMessage = {};
var sending = false;
var sendRetries = 0;

function sendToWatch(dictionary) {
  for (var key in dictionary) {
    pendingMessage[key] = dictionary[key];
  }
  sendPending();
}

function sendPending() {
  if (sending || Object.keys(pendingMessage).length === 0) return;
  
  var message = pendingMessage;
  pendingMessage = {};
  sending = true;
  console.log('Sending to watch: ' + JSON.stringify(message));
  
  Pebble.sendAppMessage(message, function() {
    sending = false;
    sendRetries = 0;
    sendPending();
  }, function(e) {
    console.log('Failed to send to watch: ' + JSON.stringify(e));
    if (sendRetries >= MAX_SEND_RETRIES) {
      sending = false;
      sendRetries = 0;
      return;
    }
    sendRetries++;
    // Newer values win over the ones that failed
    for (var key in pendingMessage) {
      message[key] = pendingMessage[key];
    }
    pendingMessage = message;
    setTimeout(function() {
      sending = false;
      sendPending();
    }, 1000 * sendRetries);
  });
}

// One property of a data instance in the given shape. Any of them can be missing.
function getValue(instance, property, shape, field) {
  var shapes = instance && instance.properties && instance.properties[property];
  var value = shapes && shapes[shape] && shapes[shape][field];
  return value === undefined ? null : value;
}

function getText(instance, property) {
  return getValue(instance, property, 'shortText', 'text') ||
         getValue(instance, property, 'longText', 'text') || '';
}

// Pebble's weather condition codes: the watch's day icon ID (night icons are 8
// higher) and the word shown under it
var WEATHER_CONDITIONS = {
  sun: { icon: 0, word: 'Sunny' },
  partly_cloudy: { icon: 1, word: 'Cloudy' },
  cloudy: { icon: 2, word: 'Cloudy' },
  light_rain: { icon: 3, word: 'Rain' },
  heavy_rain: { icon: 4, word: 'Rain' },
  light_snow: { icon: 5, word: 'Snow' },
  heavy_snow: { icon: 6, word: 'Snow' },
  rain_and_snow: { icon: 7, word: 'Snow' }
};
var ICON_GENERIC = 99;

function isNight(instance) {
  var sunrise = getValue(instance, 'sunrise', 'timestamp', 'value');
  var sunset = getValue(instance, 'sunset', 'timestamp', 'value');
  if (sunrise === null || sunset === null) {
    var hour = new Date().getHours();
    return hour < 6 || hour >= 20;
  }
  // Compare times of day, so it doesn't matter if they are for another date
  var DAY = 24 * 60 * 60;
  function secondsAfterSunrise(time) {
    return (((time - sunrise) % DAY) + DAY) % DAY;
  }
  return secondsAfterSunrise(Date.now() / 1000) >= secondsAfterSunrise(sunset);
}

function buildWeather(instances) {
  // The first instance is the first place in the Pebble app's weather list
  var place = instances[0];
  var dictionary = {};
  if (!place) {
    dictionary[MessageKeys.Condition] = 'No place';
    return dictionary;
  }
  
  var temperature = getValue(place, 'temperature', 'numericValue', 'value');
  if (temperature !== null) {
    // The watch expects Fahrenheit and converts it to the chosen unit
    var unit = getValue(place, 'temperature', 'numericValue', 'unit') || '';
    var fahrenheit = unit.indexOf('C') !== -1 ? temperature * 9 / 5 + 32 : temperature;
    dictionary[MessageKeys.Temperature] = Math.round(fahrenheit);
  }
  
  var night = isNight(place);
  var condition = WEATHER_CONDITIONS[getText(place, 'condition_code')];
  var word = condition ? condition.word : '--';
  if (word === 'Sunny' && night) {
    word = 'Clear';
  }
  // Fog and storms have no code of their own
  var special = getText(place, 'condition').match(/fog|mist|storm/i);
  if (special) {
    word = special[0].charAt(0).toUpperCase() + special[0].slice(1).toLowerCase();
  }
  dictionary[MessageKeys.Condition] = word;
  dictionary[MessageKeys.WeatherIcon] = condition ? condition.icon + (night ? 8 : 0) : ICON_GENERIC;
  return dictionary;
}

// Shorten to a number of UTF-8 bytes without splitting a character
function truncateUtf8(text, maxBytes) {
  var bytes = 0;
  for (var i = 0; i < text.length; i++) {
    var code = text.charCodeAt(i);
    var isPair = code >= 0xD800 && code <= 0xDBFF;
    bytes += code < 0x80 ? 1 : code < 0x800 ? 2 : isPair ? 4 : 3;
    if (bytes > maxBytes) return text.slice(0, i);
    if (isPair) i++;
  }
  return text;
}

function buildEventMessage(text) {
  var dictionary = {};
  dictionary[MessageKeys.EventStart] = 0;
  dictionary[MessageKeys.EventAllDay] = 0;
  dictionary[MessageKeys.EventTitle] = text;
  return dictionary;
}

function buildCalendar(instances) {
  var DAY = 24 * 60 * 60;
  var now = Date.now() / 1000;
  var tomorrow = new Date();
  tomorrow.setHours(24, 0, 0, 0);
  tomorrow = tomorrow.getTime() / 1000;
  
  var events = [];
  instances.forEach(function(instance) {
    var start = getValue(instance, 'starts_at', 'timestamp', 'value');
    if (start === null) return;
    var allDay = getValue(instance, 'all_day', 'boolean', 'value') === true;
    var end = getValue(instance, 'ends_at', 'timestamp', 'value');
    if (allDay && start % DAY === 0) {
      // Midnight UTC stands for a date, so move it to midnight here
      var offset = new Date(start * 1000).getTimezoneOffset() * 60;
      start += offset;
      end = end === null ? null : end + offset;
    }
    // Keep a timed event for 5 minutes after it starts, and an all-day one
    // until it is over
    var until = allDay ? Math.max(end || 0, start + DAY) : start + 5 * 60;
    if (until <= now) return;
    events.push({
      start: start,
      allDay: allDay,
      // Timed events today come first, then all-day ones, then later days
      rank: start >= tomorrow ? 2 : allDay ? 1 : 0,
      title: getText(instance, 'name') || 'Event'
    });
  });
  if (events.length === 0) {
    return buildEventMessage('No events');
  }
  
  events.sort(function(a, b) {
    return a.rank - b.rank || a.start - b.start;
  });
  var next = events[0];
  var dictionary = {};
  dictionary[MessageKeys.EventStart] = Math.round(next.start);
  dictionary[MessageKeys.EventAllDay] = next.allDay ? 1 : 0;
  dictionary[MessageKeys.EventTitle] = truncateUtf8(next.title, 47);
  return dictionary;
}

function buildPhone(instances) {
  var level = getValue(instances[0], 'battery_level', 'numericValue', 'value');
  var dictionary = {};
  dictionary[MessageKeys.PhoneBattery] = level === null ? -1 : Math.round(level);
  return dictionary;
}

// Data built into the Pebble app (version 2.0.0 and later). The bits must match
// the DATA_ values in src/c/modules.c.
var sources = [
  {
    bit: 1,
    category: 'weather',
    item: 'location',
    properties: ['temperature', 'condition', 'condition_code', 'sunrise', 'sunset'],
    build: buildWeather,
    buildError: function(text) {
      var dictionary = {};
      dictionary[MessageKeys.Condition] = text.word;
      return dictionary;
    }
  },
  {
    bit: 2,
    category: 'calendar',
    item: 'event',
    properties: ['name', 'starts_at', 'ends_at', 'all_day'],
    build: buildCalendar,
    buildError: function(text) {
      return buildEventMessage(text.sentence);
    }
  },
  {
    bit: 4,
    category: 'phone',
    item: 'phone_state',
    properties: ['battery_level'],
    build: buildPhone,
    buildError: function() {
      return buildPhone([]);
    }
  }
];

var ERROR_NOT_ALLOWED = { word: 'Blocked', sentence: 'Allow access in Pebble app' };
var ERROR_OLD_APP = { word: 'Update', sentence: 'Update the Pebble app' };
var ERROR_UNAVAILABLE = { word: '--', sentence: 'Not available' };

function sendSource(source) {
  var dictionary = null;
  if (source.instances) {
    dictionary = source.build(source.instances);
  } else if (source.error) {
    dictionary = source.buildError(source.error);
  }
  if (dictionary) {
    source.lastSent = JSON.stringify(dictionary);
    sendToWatch(dictionary);
  }
}

function stopSource(source) {
  if (source.subscription) {
    source.subscription.unsubscribe();
    source.subscription = null;
  }
}

function startSource(source) {
  if (typeof Pebble.subscribeToSource !== 'function') {
    source.error = ERROR_OLD_APP;
    return;
  }
  try {
    source.subscription = Pebble.subscribeToSource({
      category: source.category,
      item: source.item,
      properties: source.properties,
      onData: function(envelope) {
        source.instances = envelope.instances || [];
        source.error = null;
        // The Pebble app can repeat a reading; only wake the watch for news
        if (JSON.stringify(source.build(source.instances)) !== source.lastSent) {
          sendSource(source);
        }
      },
      onError: function(err) {
        console.log('No ' + source.category + ' data: ' + err.code + ' ' + err.message);
        source.error = err.code === 'PERMISSION_DENIED' ? ERROR_NOT_ALLOWED : ERROR_UNAVAILABLE;
        if (source.error === ERROR_NOT_ALLOWED) {
          source.instances = null;
        }
        // Otherwise keep showing the last good reading, if there is one
        if (!source.instances) {
          sendSource(source);
        }
      }
    });
  } catch (err) {
    console.log('Could not read ' + source.category + ': ' + err);
    source.error = ERROR_UNAVAILABLE;
  }
}

// Read the sources the watch asked for, stop the others, and send what is known
function updateSources(mask) {
  sources.forEach(function(source) {
    if (!(mask & source.bit)) {
      stopSource(source);
      source.instances = null;
      source.error = null;
      source.lastSent = null;
      return;
    }
    // Start over after an error, in case it was solved since
    if (source.error) {
      stopSource(source);
    }
    if (!source.subscription) {
      startSource(source);
    }
    sendSource(source);
  });
}

// Listen for when the watchface is opened
Pebble.addEventListener('ready', function() {
  console.log('PebbleKit JS ready!');
  
  // The watch answers with the data its modules need
  var dictionary = {};
  dictionary[MessageKeys.PhoneReady] = 1;
  
  // Include the saved temperature unit. If the phone has no saved value, leave
  // the watch's persisted setting alone.
  if (hasSetting(globalSettings, 'TemperatureUnit')) {
    dictionary[MessageKeys.TemperatureUnit] = getBool(globalSettings, 'TemperatureUnit', false) ? 1 : 0;
  }
  sendToWatch(dictionary);
});

// Listen for messages from the watch
Pebble.addEventListener('appmessage', function(e) {
  console.log('AppMessage received: ' + JSON.stringify(e.payload));
  
  if (e.payload.RequestData !== undefined) {
    updateSources(e.payload.RequestData);
  }
});

// Listen for when settings are saved
Pebble.addEventListener('webviewclosed', function(e) {
  if (!e || !e.response) {
    return;
  }
  
  // Settings were saved, update global state and persist
  // (the response can arrive still URL-encoded, depending on the phone app)
  var response = e.response.charAt(0) === '{' ? e.response : decodeURIComponent(e.response);
  var settings = JSON.parse(response);
  // Flatten settings before storing in globalSettings
  var flatSettings = {};
  for (var key in settings) {
    if (settings[key] && typeof settings[key] === 'object' && 'value' in settings[key]) {
      flatSettings[key] = settings[key].value;
    } else {
      flatSettings[key] = settings[key];
    }
  }
  globalSettings = flatSettings;  // Update global state with flattened format
  
  // Persist the latest settings (same flattened format Clay uses) so
  // the next launch starts with the correct values
  try {
    localStorage.setItem('clay-settings', JSON.stringify(flatSettings));
  } catch (err) {
    console.log('Failed to persist settings: ' + err);
  }
  
  // Validate module assignments - each module can only appear once
  var modules = [
    parseInt((settings.Quadrant1Module && settings.Quadrant1Module.value) || '1'),
    parseInt((settings.Quadrant2Module && settings.Quadrant2Module.value) || '2'),
    parseInt((settings.Quadrant3Module && settings.Quadrant3Module.value) || '3'),
    parseInt((settings.Quadrant4Module && settings.Quadrant4Module.value) || '4')
  ];
  
  // Check for duplicate non-empty modules
  var seen = {};
  var hasDuplicate = false;
  var duplicateModule = '';
  
  for (var i = 0; i < modules.length; i++) {
    var module = modules[i];
    if (module !== 0) { // Skip empty modules
      if (seen[module]) {
        hasDuplicate = true;
        var moduleNames = ['', 'Date', 'Weather', 'Time', 'Stats', 'Calendar', 'Phone battery', 'Heart rate'];
        duplicateModule = moduleNames[module] || 'Unknown';
        break;
      }
      seen[module] = true;
    }
  }
  
  if (hasDuplicate) {
    console.log('ERROR: Duplicate module detected: ' + duplicateModule);
    Pebble.showSimpleNotificationToPebble('Modules',
      duplicateModule + ' is chosen for more than one quadrant. Each module can only appear once.');
    return;
  }
  
  // Send settings to watch
  var dictionary = {};
  dictionary[MessageKeys.TemperatureUnit] = (settings.TemperatureUnit && settings.TemperatureUnit.value) ? 1 : 0;
  dictionary[MessageKeys.Quadrant1Module] = modules[0];
  dictionary[MessageKeys.Quadrant2Module] = modules[1];
  dictionary[MessageKeys.Quadrant3Module] = modules[2];
  dictionary[MessageKeys.Quadrant4Module] = modules[3];
  dictionary[MessageKeys.Quadrant1Background] = (settings.Quadrant1Background && settings.Quadrant1Background.value) ? 1 : 0;
  dictionary[MessageKeys.Quadrant2Background] = (settings.Quadrant2Background && settings.Quadrant2Background.value) ? 1 : 0;
  dictionary[MessageKeys.Quadrant3Background] = (settings.Quadrant3Background && settings.Quadrant3Background.value) ? 1 : 0;
  dictionary[MessageKeys.Quadrant4Background] = (settings.Quadrant4Background && settings.Quadrant4Background.value) ? 1 : 0;
  
  // Send color values if available (for color platforms)
  if (settings.Quadrant1Color && settings.Quadrant1Color.value) {
    dictionary[MessageKeys.Quadrant1Color] = parseInt(settings.Quadrant1Color.value);
  }
  if (settings.Quadrant2Color && settings.Quadrant2Color.value) {
    dictionary[MessageKeys.Quadrant2Color] = parseInt(settings.Quadrant2Color.value);
  }
  if (settings.Quadrant3Color && settings.Quadrant3Color.value) {
    dictionary[MessageKeys.Quadrant3Color] = parseInt(settings.Quadrant3Color.value);
  }
  if (settings.Quadrant4Color && settings.Quadrant4Color.value) {
    dictionary[MessageKeys.Quadrant4Color] = parseInt(settings.Quadrant4Color.value);
  }
  
  // Send auto text color toggles (default to true if not set)
  dictionary[MessageKeys.Quadrant1AutoTextColor] = (settings.Quadrant1AutoTextColor && settings.Quadrant1AutoTextColor.value !== false) ? 1 : 0;
  dictionary[MessageKeys.Quadrant2AutoTextColor] = (settings.Quadrant2AutoTextColor && settings.Quadrant2AutoTextColor.value !== false) ? 1 : 0;
  dictionary[MessageKeys.Quadrant3AutoTextColor] = (settings.Quadrant3AutoTextColor && settings.Quadrant3AutoTextColor.value !== false) ? 1 : 0;
  dictionary[MessageKeys.Quadrant4AutoTextColor] = (settings.Quadrant4AutoTextColor && settings.Quadrant4AutoTextColor.value !== false) ? 1 : 0;
  
  // Send custom text colors if available (for color platforms)
  if (settings.Quadrant1TextColor && settings.Quadrant1TextColor.value) {
    dictionary[MessageKeys.Quadrant1TextColor] = parseInt(settings.Quadrant1TextColor.value);
  }
  if (settings.Quadrant2TextColor && settings.Quadrant2TextColor.value) {
    dictionary[MessageKeys.Quadrant2TextColor] = parseInt(settings.Quadrant2TextColor.value);
  }
  if (settings.Quadrant3TextColor && settings.Quadrant3TextColor.value) {
    dictionary[MessageKeys.Quadrant3TextColor] = parseInt(settings.Quadrant3TextColor.value);
  }
  if (settings.Quadrant4TextColor && settings.Quadrant4TextColor.value) {
    dictionary[MessageKeys.Quadrant4TextColor] = parseInt(settings.Quadrant4TextColor.value);
  }
  
  console.log('Sending settings to watch: ' + JSON.stringify(dictionary));
  
  // The watch asks for new data itself if its modules changed
  sendToWatch(dictionary);
});
