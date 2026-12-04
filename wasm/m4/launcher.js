/* launcher.js -- FlightGear browser launcher (M4)
 *
 * TYPE: plain classic script, deliberately NOT an ES module.
 *   It is loaded with <script src="launcher.js"></script> so the page also
 *   works from file:// and so it can lazily append the Emscripten
 *   terrain.js classic script, which defines the global FGModule factory.
 *   Appending a module script from file:// would be blocked by CORS, and the
 *   Emscripten output is a classic script anyway.
 *
 * SHAPE:
 *   - everything above "BROWSER UI" is pure (no DOM, no window): state
 *     normalisation, argv building, filtering/sorting, formatting, storage.
 *     It is reusable under Node (module.exports at the bottom) and that is
 *     exactly what ?selftest=1 exercises.
 *   - everything below "BROWSER UI" is only reached when `document` exists.
 *
 * The launcher replaces the Qt fglauncher/fgqmlui: it collects the minimal
 * first-flight selections and turns them into the argv array handed to
 * mod.callMain(), where src/Main/options.cxx parses them.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
(function (global) {
  'use strict';

  /* ------------------------------------------------------------------ *
   * constants (verified against src/Main/options.cxx, 2026-12-04)
   * ------------------------------------------------------------------ */

  var VERSION = 1;

  // One key, one version. Bump VERSION (and keep the old key readable if you
  // ever need a migration) rather than adding more keys.
  var STORAGE_KEY = 'fg-launcher-v1';

  // Same cache name as wasm/m4/index.html -- a second visit after the M3/M4
  // pages has the assets warm already.
  var CACHE_NAME = 'fg-assets-v1';

  // Environment.qml:48 choices map to these; options.cxx:1935
  // ("timeofday", default "noon"). The empty string means "let the sim
  // decide" and emits no argument at all.
  var TIMEOFDAY_CHOICES = ['', 'dawn', 'morning', 'noon', 'afternoon',
                           'dusk', 'evening', 'midnight'];

  var STATUSES = ['production', 'beta', 'alpha', 'development', 'unknown'];


  // SimGear's option parsing splices these strings into a property tree; a
  // space or newline there is always a bug, never a legitimate value. The
  // assertion is defensive and is one of the selftest checks.
  var ARG_WHITESPACE = /[ \t\r\n\f\v]/;

  var SORT_MODES = ['name', 'id', 'status', 'size'];

  /* ------------------------------------------------------------------ *
   * pure: small helpers
   * ------------------------------------------------------------------ */

  function str(v) {
    return v === null || v === undefined ? '' : String(v).trim();
  }

  function arr(v) {
    return Array.isArray(v) ? v : [];
  }

  function num(v) {
    if (v === null || v === undefined || v === '') return null;
    var n = Number(v);
    return isFinite(n) && n >= 0 ? n : null;
  }

  /* ------------------------------------------------------------------ *
   * pure: state
   * ------------------------------------------------------------------ */

  function defaultState() {
    return {
      aircraft: '',
      airport: '',
      runway: '',
      parking: '',
      timeofday: 'noon'
    };
  }

  /**
   * Coerce anything into the canonical state shape. Missing/null fields
   * become ''. Airport and runway are upper-cased because options.cxx
   * (fgOptAirport / fgOptRunway) upper-cases them anyway, and doing it here
   * keeps the summary, the arguments and the saved state identical.
   */
  function normalizeState(raw) {
    raw = raw && typeof raw === 'object' ? raw : {};
    // normalizeState never invents a value: missing or unrecognised becomes
    // '', which buildArgs omits so options.cxx applies its own default
    // (options.cxx:1935, default "noon"). defaultState() is what carries the
    // explicit "noon" for a fresh launch.
    var tod = str(raw.timeofday).toLowerCase();
    if (TIMEOFDAY_CHOICES.indexOf(tod) === -1) tod = '';
    return {
      aircraft: str(raw.aircraft),
      airport: str(raw.airport).toUpperCase(),
      runway: str(raw.runway).toUpperCase(),
      parking: str(raw.parking),
      timeofday: tod
    };
  }

  /**
   * buildArgs(state) -> string[] : exactly the option strings that
   * src/Main/options.cxx understands, in the canonical order, with empty
   * fields omitted.
   *
   *   --aircraft=<id>      options.cxx:1992  -> /sim/aircraft
   *   --airport=<UPPER>    options.cxx:1871  -> fgOptAirport
   *   --runway=<id>        options.cxx:1872  -> fgOptRunway
   *   --parking-id=<id>    options.cxx:2006  -> fgOptParkpos
   *   --timeofday=<arg>    options.cxx:1935  -> /sim/startup/time-offset-type
   *
   * Throws if any produced argument contains whitespace (defensive
   * assertion -- see ARG_WHITESPACE). Callers that accept free text should
   * catch and report that.
   */
  function buildArgs(state) {
    var s = normalizeState(state);
    var args = [];

    if (s.aircraft) args.push('--aircraft=' + s.aircraft);
    if (s.airport) args.push('--airport=' + s.airport);
    if (s.runway) args.push('--runway=' + s.runway);
    if (s.parking) args.push('--parking-id=' + s.parking);
    if (s.timeofday) args.push('--timeofday=' + s.timeofday);

    for (var i = 0; i < args.length; ++i) {
      if (ARG_WHITESPACE.test(args[i])) {
        throw new Error('launcher: option argument contains whitespace: ' +
                        JSON.stringify(args[i]));
      }
    }
    return args;
  }

  /** A human summary of the state, for the flight bar. Pure. */
  function describeState(state) {
    var s = normalizeState(state);
    var parts = [];
    parts.push(s.aircraft ? s.aircraft : 'default aircraft');
    if (s.airport) {
      var loc = s.airport;
      if (s.runway) loc += ' rwy ' + s.runway;
      else loc += ' (active runway)';
      if (s.parking) loc += ' @ ' + s.parking;
      parts.push(loc);
    } else {
      parts.push('default location');
    }
    parts.push(s.timeofday || 'default time');
    return parts.join(' \u00b7 ');
  }

  /* ------------------------------------------------------------------ *
   * pure: catalogue + airport normalisation
   * ------------------------------------------------------------------ */

  /** Raw free-text status -> the small enum from M4-AIRCRAFT-CATALOGUE 5.1. */
  function normalizeStatus(raw) {
    var s = str(raw).toLowerCase();
    if (!s) return 'unknown';
    if (s.indexOf('alpha') !== -1) return 'alpha';
    if (/beta|preview|\brc\b/.test(s)) return 'beta';
    if (/dev|experimental|\bwip\b|unstable/.test(s)) return 'development';
    if (/prod|stable|mature|release/.test(s)) return 'production';
    return 'unknown';
  }

  function normalizeAircraft(a) {
    a = a && typeof a === 'object' ? a : {};
    var id = str(a.id);
    var name = str(a.name) || id || '(unnamed)';
    return {
      id: id,
      name: name,
      dir: str(a.dir) || id,
      model: str(a.model),
      thumb: str(a.thumb),
      thumbW: num(a.thumbW),
      thumbH: num(a.thumbH),
      zip: str(a.zip),
      bytes: num(a.bytes),
      md5: str(a.md5),
      rev: str(a.rev),
      status: normalizeStatus(a.status),
      statusRaw: str(a.status) || 'unknown',
      minFg: str(a.minFg || a['min-fg-version']),
      tags: arr(a.tags).map(str).filter(Boolean),
      variants: arr(a.variants).map(function (v) {
        v = v && typeof v === 'object' ? v : {};
        return { id: str(v.id), name: str(v.name) || str(v.id), variantOf: str(v.variantOf) };
      }).filter(function (v) { return v.id; })
    };
  }

  /**
   * Accepts the documented shape ({"schema":1,"aircraft":[...]}) and a bare
   * array, because the CI emitter and hand-written fixtures will not always
   * agree. Never throws.
   */
  function normalizeCatalogue(json) {
    var out = {
      schema: 1,
      generated: null,
      base: '',
      thumbBase: '',
      count: 0,
      aircraft: []
    };
    if (Array.isArray(json)) {
      out.aircraft = json.map(normalizeAircraft);
    } else if (json && typeof json === 'object') {
      if (json.aircraft) out.aircraft = arr(json.aircraft).map(normalizeAircraft);
      if (num(json.schema) !== null) out.schema = num(json.schema);
      out.generated = str(json.generated) || null;
      out.base = str(json.base);
      out.thumbBase = str(json.thumbBase);
    }
    out.aircraft = out.aircraft.filter(function (a) { return a.id; });
    // Selection is keyed on `id` (aircraftCard sets aria-selected and the
    // grid re-renders by comparing a.id), so a hand-written catalogue with a
    // repeated id would light up two cards at once. gen-catalogue.py already
    // dedupes (real FGAddon has a `p2v`/`p2v` pair), but the launcher must
    // not depend on the generator: keep the first definition, drop the rest.
    var seen = {};
    out.aircraft = out.aircraft.filter(function (a) {
      if (Object.prototype.hasOwnProperty.call(seen, a.id)) return false;
      seen[a.id] = true;
      return true;
    });
    out.count = out.aircraft.length;
    return out;
  }

  function normalizeAirport(a) {
    a = a && typeof a === 'object' ? a : {};
    var icao = str(a.icao || a.id || a.ident).toUpperCase();
    var runways = arr(a.runways).map(function (r) {
      if (typeof r === 'string') return { id: str(r).toUpperCase(), lengthM: null, surface: '' };
      r = r && typeof r === 'object' ? r : {};
      return {
        id: str(r.id || r.ident || r.name).toUpperCase(),
        lengthM: num(r.lengthM !== undefined ? r.lengthM : r.length),
        surface: str(r.surface)
      };
    }).filter(function (r) { return r.id; });
    var parking = arr(a.parking || a.parkings).map(function (p) {
      if (typeof p === 'string') return { id: p, name: p };
      p = p && typeof p === 'object' ? p : {};
      return { id: str(p.id || p.name), name: str(p.name) || str(p.id) };
    }).filter(function (p) { return p.id; });
    return {
      icao: icao,
      name: str(a.name) || icao,
      city: str(a.city) || '',
      country: str(a.country) || '',
      elevationFt: num(a.elevationFt !== undefined ? a.elevationFt : a.elevation),
      runways: runways,
      parking: parking
    };
  }

  function normalizeAirports(json) {
    var list = Array.isArray(json) ? json
             : (json && typeof json === 'object' ? arr(json.airports) : []);
    return list.map(normalizeAirport).filter(function (a) { return a.icao; });
  }

  /**
   * Thumbnails are paths relative to the staging root (M4-AIRCRAFT-CATALOGUE
   * 5.1), not derivable from the id. A relative path is therefore already
   * correct as-is: the browser resolves it against this page, which is the
   * staging root. Only an explicit thumbBase (a CDN mirror) is prepended;
   * `base` is the *zip* base and must not be used for thumbnails.
   */
  function thumbUrl(entry, catalogue) {
    var t = str(entry && entry.thumb);
    if (!t) return '';
    if (/^[a-z][a-z0-9+.-]*:/i.test(t) || t.indexOf('//') === 0) return t;
    var base = str(catalogue && catalogue.thumbBase);
    if (!base) return t;
    return base.replace(/\/+$/, '') + '/' + t.replace(/^\/+/, '');
  }

  /* ------------------------------------------------------------------ *
   * pure: filtering + sorting (unit-testable, no DOM)
   * ------------------------------------------------------------------ */

  function lower(v) { return str(v).toLowerCase(); }

  /**
   * filterAircraft(list, query) -> list of entries whose name, id or status
   * contains `query` (case-insensitive substring). Blank query returns a
   * copy of the input.
   */
  function filterAircraft(list, query) {
    var q = lower(query);
    var src = arr(list);
    if (!q) return src.slice(0);
    return src.filter(function (a) {
      a = a || {};
      return lower(a.name).indexOf(q) !== -1 ||
             lower(a.id).indexOf(q) !== -1 ||
             lower(a.status).indexOf(q) !== -1;
    });
  }

  /**
   * filterAirports(list, query) -> ICAO / name / city substring match.
   */
  function filterAirports(list, query) {
    var q = lower(query);
    var src = arr(list);
    if (!q) return src.slice(0);
    return src.filter(function (a) {
      a = a || {};
      return lower(a.icao).indexOf(q) !== -1 ||
             lower(a.name).indexOf(q) !== -1 ||
             lower(a.city).indexOf(q) !== -1;
    });
  }

  function cmpText(a, b) {
    // numeric:true makes "737-800" sort sensibly next to "737-100".
    return String(a).localeCompare(String(b), undefined,
                                   { numeric: true, sensitivity: 'base' });
  }

  /**
   * sortAircraft(list, mode) -> a NEW sorted array. mode is one of
   * name|id|status|size. Ties fall back to name then id so the order is
   * stable and testable.
   */
  function sortAircraft(list, mode) {
    var m = SORT_MODES.indexOf(mode) === -1 ? 'name' : mode;
    var copy = arr(list).slice(0);
    copy.sort(function (a, b) {
      a = a || {}; b = b || {};
      var r = 0;
      if (m === 'id') r = cmpText(a.id, b.id);
      else if (m === 'status') r = cmpText(a.status, b.status);
      else if (m === 'size') {
        var av = num(a.bytes), bv = num(b.bytes);
        r = (av === null ? -1 : av) - (bv === null ? -1 : bv);
      }
      if (!r) r = cmpText(a.name, b.name);
      if (!r) r = cmpText(a.id, b.id);
      return r;
    });
    return copy;
  }

  /* ------------------------------------------------------------------ *
   * pure: formatting
   * ------------------------------------------------------------------ */

  var BYTE_UNITS = ['KB', 'MB', 'GB', 'TB'];

  /** humanBytes(102498) === '100.1 KB' ; null/undefined -> em dash. */
  function humanBytes(n) {
    var v = num(n);
    if (v === null) return '\u2014';
    if (v < 1024) return Math.round(v) + ' B';
    var unit = 0;
    v = v / 1024;
    while (v >= 1024 && unit < BYTE_UNITS.length - 1) { v = v / 1024; ++unit; }
    // Three significant digits: "512 B", "100.1 KB", "3.0 MB".
    var digits = v < 10 ? 2 : (v < 1000 ? 1 : 0);
    return v.toFixed(digits) + ' ' + BYTE_UNITS[unit];
  }

  /** runway length, metres -> feet, for the airport list. Pure + total. */
  function lengthLabel(runway) {
    var m = num(runway && runway.lengthM);
    if (m === null || m <= 0) return '';
    return Math.round(m) + ' m \u00b7 ' + Math.round(m * 3.280839895) + ' ft';
  }

  /* ------------------------------------------------------------------ *
   * pure: persistence (must never be able to break boot)
   * ------------------------------------------------------------------ */

  /**
   * loadState(storage) -> state. Any problem (private mode getItem throwing,
   * corrupt JSON, older/newer schema version) yields the default state.
   */
  function loadState(storage, key) {
    try {
      if (!storage) return defaultState();
      var raw = storage.getItem(key || STORAGE_KEY);
      if (!raw) return defaultState();
      var obj = JSON.parse(raw);
      if (!obj || typeof obj !== 'object') return defaultState();
      if (obj.v !== VERSION) return defaultState();   // version guard
      return normalizeState(obj.state || obj);
    } catch (e) {
      return defaultState();
    }
  }

  /**
   * saveState(storage, state) -> boolean. Never throws: localStorage in
   * private mode / over quota must not stop the flight.
   */
  function saveState(storage, state, key) {
    try {
      if (!storage) return false;
      storage.setItem(key || STORAGE_KEY, JSON.stringify({
        v: VERSION,
        savedAt: new Date().toISOString(),
        state: normalizeState(state)
      }));
      return true;
    } catch (e) {
      return false;
    }
  }

  /* ------------------------------------------------------------------ *
   * pure: selftest
   * ------------------------------------------------------------------ */

  var FIXTURE_AIRCRAFT = [
    { id: 'c172r', name: 'Cessna 172R', status: 'production', bytes: 102498,
      minFg: '2018.2.0', thumb: 'thumbnails/c172r_thumbnail.jpg', thumbW: 171, thumbH: 128 },
    { id: 'ASK13', name: 'ASK 13', status: 'Beta', bytes: 2048 },
    { id: 'A320-family', name: 'Airbus A320 Family', status: 'alpha', bytes: 3145728 },
    { id: '4cv', name: 'Renault 4CV', status: 'unknown', bytes: 512,
      variants: [{ id: '4cvPolice', name: '4 CV Renault Police', variantOf: '4cv' }] }
  ];

  var FIXTURE_AIRPORTS = [
    { icao: 'EGKL', name: 'Deanland', city: 'Lewes', runways: ['09', '27'] },
    { icao: 'EGLL', name: 'London Heathrow', city: 'London',
      runways: [{ id: '09L', lengthM: 3902 }, { id: '27R', lengthM: 3902 }] },
    { icao: 'KJFK', name: 'John F Kennedy Intl', city: 'New York', runways: ['04L'] }
  ];

  function makeMemoryStorage() {
    var map = {};
    return {
      getItem: function (k) { return Object.prototype.hasOwnProperty.call(map, k) ? map[k] : null; },
      setItem: function (k, v) { map[k] = String(v); },
      removeItem: function (k) { delete map[k]; }
    };
  }

  /**
   * runSelftest() -> { ok, lines: [{text, cls}], failures: [] }
   * Pure (no DOM). Exercised by the browser CI step that loads
   * ?selftest=1 and greps the page log for 'LAUNCHER SELFTEST OK'.
   */
  function runSelftest() {
    var lines = [];
    var failures = [];

    function ok(cond, msg) {
      if (cond) lines.push({ text: 'ok   ' + msg, cls: 'ok' });
      else { lines.push({ text: 'FAIL ' + msg, cls: 'err' }); failures.push(msg); }
    }
    function eq(actual, expected, msg) {
      var a = JSON.stringify(actual), b = JSON.stringify(expected);
      if (a === b) lines.push({ text: 'ok   ' + msg, cls: 'ok' });
      else {
        lines.push({ text: 'FAIL ' + msg, cls: 'err' });
        lines.push({ text: '       expected ' + b, cls: 'err' });
        lines.push({ text: '       actual   ' + a, cls: 'err' });
        failures.push(msg);
      }
    }
    function throws(fn, msg) {
      var threw = false;
      try { fn(); } catch (e) { threw = true; }
      ok(threw, msg);
    }

    // --- buildArgs ------------------------------------------------------
    eq(buildArgs({ aircraft: 'c172r', airport: 'egkl', runway: '09',
                   parking: 'A12', timeofday: 'noon' }),
       ['--aircraft=c172r', '--airport=EGKL', '--runway=09',
        '--parking-id=A12', '--timeofday=noon'],
       'buildArgs maps full state to the documented option strings');

    eq(buildArgs({}), [], 'buildArgs({}) emits nothing');
    eq(buildArgs(defaultState()).filter(function (a) {
         return a.indexOf('--timeofday=') === 0;
       }), ['--timeofday=noon'],
       'default state carries the documented noon default');

    eq(buildArgs({ aircraft: 'c172r' }), ['--aircraft=c172r'],
       'empty fields are omitted');

    eq(buildArgs({ aircraft: '  c172r  ', airport: ' egkl ' }),
       ['--aircraft=c172r', '--airport=EGKL'],
       'values are trimmed and airport upper-cased');

    eq(buildArgs({ aircraft: 'c172r', runway: '09l' }),
       ['--aircraft=c172r', '--runway=09L'],
       'runway is upper-cased, as fgOptRunway does');

    eq(buildArgs({ timeofday: 'MIDNIGHT' }), ['--timeofday=midnight'],
       'timeofday is lower-cased');

    eq(buildArgs({ timeofday: 'not-a-time' }), [],
       'unknown timeofday is dropped, not guessed');

    throws(function () { buildArgs({ aircraft: 'Cessna 172' }); },
           'buildArgs throws on a space in an argument');
    throws(function () { buildArgs({ airport: 'EG\nKL' }); },
           'buildArgs throws on a newline in an argument');

    var generated = buildArgs({ aircraft: 'c172r', airport: 'EGKL', timeofday: 'noon' });
    var clean = generated.every(function (a) {
      return !ARG_WHITESPACE.test(a) && a.indexOf('--') === 0;
    });
    ok(clean, 'every generated argument is "--option", whitespace-free');

    // --- state normalisation -------------------------------------------
    var norm = normalizeState({ aircraft: ' c172r ', airport: 'egkl', timeofday: 'NOON' });
    eq(norm, { aircraft: 'c172r', airport: 'EGKL', runway: '', parking: '',
               timeofday: 'noon' }, 'normalizeState trims/cases into a stable shape');
    eq(normalizeState(null), { aircraft: '', airport: '', runway: '', parking: '',
                               timeofday: '' },
       'normalizeState(null) invents nothing (it is not defaultState)');

    // --- filtering ------------------------------------------------------
    eq(filterAircraft(FIXTURE_AIRCRAFT, 'cessna').map(function (a) { return a.id; }),
       ['c172r'], 'filterAircraft matches by name, case-insensitively');
    eq(filterAircraft(FIXTURE_AIRCRAFT, 'C172').map(function (a) { return a.id; }),
       ['c172r'], 'filterAircraft matches by id');
    eq(filterAircraft(FIXTURE_AIRCRAFT, 'alpha').map(function (a) { return a.id; }),
       ['A320-family'], 'filterAircraft matches by status');
    eq(filterAircraft(FIXTURE_AIRCRAFT, '').length, 4,
       'filterAircraft with a blank query returns everything');
    eq(filterAircraft(FIXTURE_AIRCRAFT, 'zzz').length, 0,
       'filterAircraft returns nothing for a miss');
    ok(filterAircraft(FIXTURE_AIRCRAFT, '').length === FIXTURE_AIRCRAFT.length,
       'filterAircraft copies rather than aliases the input');

    eq(filterAirports(FIXTURE_AIRPORTS, 'egkl').map(function (a) { return a.icao; }),
       ['EGKL'], 'filterAirports matches by ICAO');
    eq(filterAirports(FIXTURE_AIRPORTS, 'heathrow').map(function (a) { return a.icao; }),
       ['EGLL'], 'filterAirports matches by name');
    eq(filterAirports(FIXTURE_AIRPORTS, 'new york').map(function (a) { return a.icao; }),
       ['KJFK'], 'filterAirports matches by city');

    // --- sorting --------------------------------------------------------
    var byName = sortAircraft(FIXTURE_AIRCRAFT, 'name');
    eq(byName[0].id, 'A320-family', 'sortAircraft by name puts Airbus first');
    eq(FIXTURE_AIRCRAFT[0].id, 'c172r', 'sortAircraft does not mutate its input');
    var bySize = sortAircraft(FIXTURE_AIRCRAFT, 'size');
    eq(bySize[0].id, '4cv', 'sortAircraft by size puts the smallest first');

    // --- formatting + catalogue ----------------------------------------
    eq(humanBytes(102498), '100.1 KB', 'humanBytes formats a catalogue size');
    eq(humanBytes(512), '512 B', 'humanBytes keeps small sizes in bytes');
    eq(humanBytes(null), '\u2014', 'humanBytes is total for missing sizes');

    // --- describeState --------------------------------------------------
    eq(describeState({ aircraft: 'c172r', airport: 'egkl', runway: '09',
                       timeofday: 'noon' }),
       'c172r \u00b7 EGKL rwy 09 \u00b7 noon',
       'describeState shows aircraft, airport+runway and time');
    eq(describeState({ airport: 'EGLL' }).indexOf('default aircraft') !== -1, true,
       'describeState falls back to "default aircraft"');
    eq(describeState({}).indexOf('default location') !== -1, true,
       'describeState falls back to "default location"');
    eq(describeState({}).indexOf('default time') !== -1, true,
       'describeState falls back to "default time"');
    eq(describeState({ airport: 'EGLL', parking: 'A12' }),
       'default aircraft \u00b7 EGLL (active runway) @ A12 \u00b7 default time',
       'describeState adds parking and the active-runway note');
    eq(describeState({ airport: 'EGKL', timeofday: 'not-a-time' }),
       'default aircraft \u00b7 EGKL (active runway) \u00b7 default time',
       'describeState drops an unknown timeofday, matching buildArgs');

    // --- normalizeAircraft ----------------------------------------------
    var ac = normalizeAircraft({ id: ' c172r ', name: '', status: 'Beta',
                                 thumb: 'thumbnails/c172r_thumbnail.jpg',
                                 thumbW: '171', bytes: '102498',
                                 'min-fg-version': '2018.2.0',
                                 tags: [' ga ', '', null],
                                 variants: [{ id: '4cvPolice', name: '',
                                              variantOf: '4cv' }, { name: 'orphan' }] });
    eq(ac.id, 'c172r', 'normalizeAircraft trims the id');
    eq(ac.name, 'c172r', 'normalizeAircraft falls back to id for a blank name');
    eq(ac.status, 'beta', 'normalizeAircraft normalises status');
    eq(ac.statusRaw, 'Beta', 'normalizeAircraft keeps the raw status text');
    eq(ac.thumbW, 171, 'normalizeAircraft coerces numeric strings');
    eq(ac.bytes, 102498, 'normalizeAircraft coerces bytes');
    eq(ac.minFg, '2018.2.0', 'normalizeAircraft accepts the archived min-fg-version key');
    eq(ac.tags, ['ga'], 'normalizeAircraft trims and drops blank tags');
    eq(ac.variants.map(function (v) { return v.id; }), ['4cvPolice'],
       'normalizeAircraft drops variants with no id');
    eq(ac.variants[0].name, '4cvPolice',
       'normalizeAircraft falls back to the variant id for a blank name');
    eq(normalizeAircraft(null).id, '', 'normalizeAircraft(null) invents nothing');
    eq(normalizeAircraft(undefined).name, '(unnamed)',
       'normalizeAircraft(undefined) has a stable display name');

    // --- normalizeAirport -----------------------------------------------
    var ap = normalizeAirport({ ident: 'egll', name: 'London Heathrow',
                                runways: ['09l',
                                          { ident: '27r', length: '3902', surface: 'ASP' },
                                          { lengthM: 1 }],
                                parkings: [{ name: 'A12' }, { id: 'B7', name: '' }] });
    eq(ap.icao, 'EGLL', 'normalizeAirport takes ident and upper-cases it');
    eq(ap.runways.map(function (r) { return r.id; }), ['09L', '27R'],
       'normalizeAirport accepts string/object runways and drops an id-less one');
    eq(ap.runways[0].lengthM, null, 'normalizeAirport leaves a bare runway length null');
    eq(ap.runways[1].lengthM, 3902, 'normalizeAirport accepts the archived `length` key');
    eq(ap.runways[1].surface, 'ASP', 'normalizeAirport keeps the surface');
    eq(ap.parking.map(function (p) { return p.id; }), ['A12', 'B7'],
       'normalizeAirport accepts object parkings');
    eq(ap.name, 'London Heathrow', 'normalizeAirport keeps the name');
    eq(normalizeAirport({ name: 'No ident' }).icao, '',
       'normalizeAirport with no ident yields an empty icao');

    // --- lengthLabel ----------------------------------------------------
    eq(lengthLabel({ lengthM: 3902 }), '3902 m \u00b7 12802 ft',
       'lengthLabel converts metres to feet');
    eq(lengthLabel({ lengthM: 0 }), '', 'lengthLabel hides a zero length');
    eq(lengthLabel({}), '', 'lengthLabel hides a missing length');
    eq(lengthLabel(null), '', 'lengthLabel is total for a null runway');
    eq(lengthLabel('09'), '', 'lengthLabel is total for a non-object runway');

    eq(normalizeStatus('Production/Stable'), 'production', 'normalizeStatus maps raw free text');
    eq(normalizeStatus('Alpha'), 'alpha', 'normalizeStatus maps alpha');
    eq(normalizeStatus(''), 'unknown', 'normalizeStatus is total');

    // STATUSES is the documented enum (M4-AIRCRAFT-CATALOGUE 5.1). Keep it
    // honest: every raw status the fixture throws at it must land inside the
    // enum, otherwise the UI's status filter silently drops rows.
    ok(FIXTURE_AIRCRAFT.every(function (a) {
         return STATUSES.indexOf(normalizeStatus(a.status)) !== -1;
       }),
       'normalizeStatus only ever yields a STATUSES member');
    ok(['', null, undefined, '???', '  '].every(function (v) {
         return STATUSES.indexOf(normalizeStatus(v)) !== -1;
       }),
       'normalizeStatus stays inside STATUSES for junk input');

    var cat = normalizeCatalogue({ schema: 1, base: 'https://x/y/',
                                   aircraft: FIXTURE_AIRCRAFT });
    eq(cat.count, 4, 'normalizeCatalogue counts entries');
    eq(normalizeCatalogue([{ id: 'a', name: 'A' }]).count, 1,
       'normalizeCatalogue accepts a bare array');
    eq(normalizeCatalogue({ aircraft: [{ id: 'p2v', name: 'First' },
                                       { id: 'p2v', name: 'Second' }] }).count, 1,
       'normalizeCatalogue keeps one entry per id (selection is id-keyed)');
    eq(normalizeCatalogue({ aircraft: [{ id: 'p2v', name: 'First' },
                                       { id: 'p2v', name: 'Second' }] })
         .aircraft[0].name, 'First',
       'normalizeCatalogue keeps the FIRST definition of a repeated id');
    eq(thumbUrl({ thumb: 'thumbnails/c172r_thumbnail.jpg' }, cat),
       'thumbnails/c172r_thumbnail.jpg',
       'thumbUrl leaves staged relative paths alone');
    eq(thumbUrl({ thumb: 'https://cdn/x.jpg' }, cat), 'https://cdn/x.jpg',
       'thumbUrl passes absolute URLs through');

    var air = normalizeAirports({ airports: FIXTURE_AIRPORTS });
    eq(air[1].runways[0].id, '09L', 'normalizeAirports accepts object runways');
    eq(air[0].runways[0].id, '09', 'normalizeAirports accepts string runways');

    // --- persistence ----------------------------------------------------
    var mem = makeMemoryStorage();
    var saved = { aircraft: 'c172r', airport: 'egkl', runway: '09',
                  parking: '', timeofday: 'dawn' };
    ok(saveState(mem, saved) === true, 'saveState writes');
    eq(loadState(mem), { aircraft: 'c172r', airport: 'EGKL', runway: '09',
                         parking: '', timeofday: 'dawn' },
       'loadState round-trips the state');

    mem.setItem(STORAGE_KEY, JSON.stringify({ v: VERSION + 1, state: saved }));
    eq(loadState(mem), defaultState(), 'loadState rejects a mismatched version');

    mem.setItem(STORAGE_KEY, '{not json');
    eq(loadState(mem), defaultState(), 'loadState survives corrupt JSON');

    var hostile = {
      getItem: function () { throw new Error('SecurityError'); },
      setItem: function () { throw new Error('QuotaExceededError'); }
    };
    eq(loadState(hostile), defaultState(), 'loadState survives a throwing storage');
    ok(saveState(hostile, saved) === false, 'saveState survives a throwing storage');

    return {
      ok: failures.length === 0,
      lines: lines,
      failures: failures
    };
  }

  /* ------------------------------------------------------------------ *
   * public API (pure surface; the browser UI appends more below)
   * ------------------------------------------------------------------ */

  var API = {
    VERSION: VERSION,
    STORAGE_KEY: STORAGE_KEY,
    CACHE_NAME: CACHE_NAME,
    TIMEOFDAY_CHOICES: TIMEOFDAY_CHOICES,
    STATUSES: STATUSES,
    SORT_MODES: SORT_MODES,
    defaultState: defaultState,
    normalizeState: normalizeState,
    buildArgs: buildArgs,
    describeState: describeState,
    normalizeStatus: normalizeStatus,
    normalizeAircraft: normalizeAircraft,
    normalizeCatalogue: normalizeCatalogue,
    normalizeAirport: normalizeAirport,
    normalizeAirports: normalizeAirports,
    thumbUrl: thumbUrl,
    filterAircraft: filterAircraft,
    filterAirports: filterAirports,
    sortAircraft: sortAircraft,
    humanBytes: humanBytes,
    lengthLabel: lengthLabel,
    loadState: loadState,
    saveState: saveState,
    runSelftest: runSelftest
  };

  global.FGLauncher = API;
  if (typeof module !== 'undefined' && module && module.exports) {
    module.exports = API;
  }

  /* ================================================================== *
   * BROWSER UI -- everything below needs a document; skip under Node.
   * ================================================================== */
  if (typeof document === 'undefined') return;

  /* ---- tiny DOM helpers --------------------------------------------- */

  function $(id) { return document.getElementById(id); }

  function el(tag, attrs, text) {
    var n = document.createElement(tag);
    if (attrs) {
      for (var k in attrs) {
        if (!Object.prototype.hasOwnProperty.call(attrs, k)) continue;
        if (attrs[k] === null || attrs[k] === undefined || attrs[k] === false) continue;
        if (k === 'class') n.className = attrs[k];
        else if (k === 'text') n.textContent = attrs[k];
        else n.setAttribute(k, attrs[k] === true ? '' : String(attrs[k]));
      }
    }
    if (text !== undefined && text !== null) n.textContent = text;
    return n;
  }

  var linesEl = null;
  var statusEl = null;
  var bootOverlay = null;
  var barFill = null;
  var pctEl = null;
  var bootLabel = null;

  function log(text, cls) {
    if (!linesEl) return;
    var d = el('div', { 'class': 'l' + (cls ? ' ' + cls : '') });
    d.textContent = text;
    linesEl.appendChild(d);
    linesEl.scrollTop = linesEl.scrollHeight;
    // Keep the DOM bounded: a long flight prints a lot.
    while (linesEl.childNodes.length > 4000) linesEl.removeChild(linesEl.firstChild);
  }

  function progress(fraction, label) {
    if (!barFill) return;
    var f = Math.max(0, Math.min(1, Number(fraction) || 0));
    barFill.style.width = (f * 100) + '%';
    if (pctEl) pctEl.textContent = Math.round(f * 100) + '%';
    if (label && bootLabel) bootLabel.textContent = label;
  }

  function setStatus(text, cls) {
    if (!statusEl) return;
    statusEl.textContent = text;
    statusEl.className = 'pill' + (cls ? ' ' + cls : '');
  }

  function showBootOverlay(show) {
    if (bootOverlay) bootOverlay.hidden = !show;
  }

  /* ---- GL call tracer (?glcheck=1) ----------------------------------- *
   * Same tracer as wasm/m4/index.html: wraps the WebGL entry points and
   * reports the first call that raises an error, with its arguments. That is
   * how the port finds state calls WebGL2 rejects under a GLES2 profile.
   *
   * It is installed from fly() BEFORE terrain.js is appended, so the wrapper
   * is in place before FGModule creates the context. log() is usable because
   * init() has already bound linesEl.
   * -------------------------------------------------------------------- */
  function wantsGlcheck() {
    // Match the exact flag value, as wantsSelftest()/wantsAutofly() do. A bare
    // substring test made ?glcheck=0 (and any value containing the word) turn
    // the tracer on, silently inflating console noise.
    try {
      return new URLSearchParams(location.search).get('glcheck') === '1';
    } catch (e) {
      return false;
    }
  }

  function installGlTracer() {
    var seen = {};
    var gl1GetError = WebGLRenderingContext.prototype.getError;
    var gl2Proto = window.WebGL2RenderingContext && WebGL2RenderingContext.prototype;
    function getErrorFor(ctx) {
      return (gl2Proto && window.WebGL2RenderingContext && ctx instanceof WebGL2RenderingContext)
        ? gl2Proto.getError : gl1GetError;
    }
    function wrap(proto) {
      if (!proto) return;
      var names = Object.getOwnPropertyNames(proto);
      for (var i = 0; i < names.length; ++i) {
        var name = names[i];
        if (name === 'constructor' || name === 'getError') continue;
        var desc = Object.getOwnPropertyDescriptor(proto, name);
        if (!desc || typeof desc.value !== 'function') continue;
        (function (name, orig) {
          proto[name] = function () {
            var r = orig.apply(this, arguments);
            var err = getErrorFor(this).call(this);
            if (err && !seen[name + err]) {
              seen[name + err] = true;
              var a = Array.prototype.slice.call(arguments, 0, 6).map(String).join(', ');
              log('GL ERROR 0x' + err.toString(16) + ' after ' + name + '(' + a + ')', 'err');
            }
            return r;
          };
        })(name, desc.value);
      }
    }
    wrap(WebGLRenderingContext.prototype);
    wrap(gl2Proto);
    log('GL tracer active');
  }

  /* ---- app state ----------------------------------------------------- */

  var APP = {
    catalogue: normalizeCatalogue(null),
    airports: [],
    aircraftQuery: '',
    airportQuery: '',
    sort: 'name',
    tab: 'aircraft',
    state: defaultState(),
    booting: false,
    booted: false,
    storage: null,
    catalogueLoaded: false
  };

  var CHOOSING_RUNWAY_MS = 6000;   // documented worst case for active-runway search

  /* ---- storage ------------------------------------------------------- */

  function getStorage() {
    // Accessing localStorage itself can throw in some locked-down modes.
    try { return global.localStorage || null; } catch (e) { return null; }
  }

  function saveNow() {
    if (saveState(APP.storage, APP.state)) return true;
    log('could not persist selections (private mode or quota); continuing', 'err');
    return false;
  }

  /* ---- selection ----------------------------------------------------- */

  function selectAircraft(id) {
    APP.state.aircraft = str(id);
    syncControls();
    updateSummary();
    saveNow();
    syncAircraftSelection();
  }

  function selectAirport(icao) {
    icao = str(icao).toUpperCase();
    // Changing airport invalidates a runway/parking from the old one.
    if (icao !== APP.state.airport) {
      APP.state.runway = '';
      APP.state.parking = '';
    }
    APP.state.airport = icao;
    syncControls();          // populates the runway/parking datalists
    updateSummary();
    saveNow();
    syncAirportSelection();
  }

  function syncAircraftSelection() {
    var grid = $('ac-grid');
    if (!grid) return;
    var cards = grid.querySelectorAll('.ac-card');
    var selected = false;
    for (var i = 0; i < cards.length; ++i) {
      var on = cards[i].getAttribute('data-id') === APP.state.aircraft;
      cards[i].setAttribute('aria-selected', on ? 'true' : 'false');
      cards[i].tabIndex = on ? 0 : -1;
      if (on) selected = true;
    }
    // Keep exactly one tab stop even if the selection is filtered out.
    if (!selected && cards.length) cards[0].tabIndex = 0;
  }

  function syncAirportSelection() {
    var list = $('ap-list');
    if (!list) return;
    var rows = list.querySelectorAll('.ap-row');
    var selected = false;
    for (var i = 0; i < rows.length; ++i) {
      var on = rows[i].getAttribute('data-icao') === APP.state.airport;
      rows[i].setAttribute('aria-selected', on ? 'true' : 'false');
      rows[i].tabIndex = on ? 0 : -1;
      if (on) selected = true;
    }
    if (!selected && rows.length) rows[0].tabIndex = 0;
  }

  /* ---- summary / argv preview --------------------------------------- */

  function updateSummary() {
    var argsEl = $('argv-preview');
    var sumEl = $('flight-summary');
    if (sumEl) sumEl.textContent = describeState(APP.state);
    if (!argsEl) return;
    try {
      var args = buildArgs(APP.state);
      argsEl.textContent = args.length ? args.join(' ') : '(no options -- sim defaults)';
      argsEl.classList.remove('bad');
    } catch (e) {
      argsEl.textContent = e.message;
      argsEl.classList.add('bad');
    }
    var warn = $('runway-warning');
    if (warn) warn.hidden = !!APP.state.runway;
    var fly = $('fly');
    if (fly) fly.disabled = APP.booting || APP.booted;
  }

  /* ---- aircraft grid -------------------------------------------------- */

  function renderAircraftGrid() {
    var grid = $('ac-grid');
    if (!grid) return;
    var all = APP.catalogue.aircraft;
    var shown = sortAircraft(filterAircraft(all, APP.aircraftQuery), APP.sort);

    grid.textContent = '';
    var frag = document.createDocumentFragment();
    for (var i = 0; i < shown.length; ++i) {
      frag.appendChild(aircraftCard(shown[i]));
    }
    grid.appendChild(frag);

    var count = $('ac-count');
    if (count) {
      count.textContent = APP.aircraftQuery
        ? shown.length + ' of ' + all.length + ' aircraft'
        : all.length + ' aircraft';
    }
    populateAircraftDatalist();
    syncAircraftSelection();
  }

  /* The datalist mirrors the whole catalogue, not the filter, so the
     free-text field can complete any id. */
  function populateAircraftDatalist() {
    var dl = $('ac-id-list');
    if (!dl) return;
    dl.textContent = '';
    var frag = document.createDocumentFragment();
    for (var i = 0; i < APP.catalogue.aircraft.length; ++i) {
      var a = APP.catalogue.aircraft[i];
      frag.appendChild(el('option', { value: a.id, label: a.name }));
    }
    dl.appendChild(frag);
  }

  function aircraftCard(a) {
    var card = el('div', {
      'class': 'ac-card',
      role: 'option',
      tabindex: '-1',
      'aria-selected': a.id === APP.state.aircraft ? 'true' : 'false',
      'data-id': a.id,
      'aria-label': a.name + ', aircraft id ' + a.id + ', status ' + a.status +
                    (a.bytes !== null ? ', ' + humanBytes(a.bytes) : '') +
                    (a.minFg ? ', requires FlightGear ' + a.minFg : '')
    });

    // 171x128 image inside a 172x128 cell: the catalogue's native thumbnail
    // size, so the browser never rescales (M4-AIRCRAFT-CATALOGUE 5.3).
    var thumb = el('div', { 'class': 'thumb' });
    var url = thumbUrl(a, APP.catalogue);
    if (url) {
      var img = el('img', {
        src: url, width: '171', height: '128', alt: '',
        loading: 'lazy', decoding: 'async'
      });
      img.addEventListener('error', function () {
        img.remove();
        thumb.classList.add('missing');
      });
      thumb.appendChild(img);
    } else {
      thumb.classList.add('missing');
    }
    thumb.appendChild(el('span', { 'class': 'ph', 'aria-hidden': 'true' }, 'no image'));
    card.appendChild(thumb);

    var meta = el('div', { 'class': 'meta' });
    meta.appendChild(el('span', { 'class': 'nm', title: a.name }, a.name));
    meta.appendChild(el('span', { 'class': 'id' }, a.id));
    card.appendChild(meta);

    var foot = el('div', { 'class': 'foot' });
    foot.appendChild(el('span', { 'class': 'badge ' + a.status }, a.status));
    foot.appendChild(el('span', { 'class': 'sz' }, humanBytes(a.bytes)));
    card.appendChild(foot);

    if (a.minFg) {
      card.appendChild(el('div', { 'class': 'minfg', title: 'minimum FlightGear version' },
                          'min FG ' + a.minFg));
    }
    if (a.variants.length) {
      card.appendChild(el('div', { 'class': 'variants' },
                          a.variants.length + ' variant' + (a.variants.length === 1 ? '' : 's')));
    }

    card.addEventListener('click', function () { selectAircraft(a.id); });
    card.addEventListener('dblclick', function () { selectAircraft(a.id); fly(); });
    return card;
  }

  /* Roving tabindex / arrow-key grid navigation, wired once. */
  function wireGridKeys(grid, itemSelector, colsFrom) {
    grid.addEventListener('keydown', function (ev) {
      var items = Array.prototype.slice.call(grid.querySelectorAll(itemSelector));
      if (!items.length) return;
      var idx = items.indexOf(document.activeElement);
      if (idx === -1) idx = 0;
      var cols = colsFrom ? colsFrom() : 1;
      var next = -1;
      switch (ev.key) {
        case 'ArrowRight': next = Math.min(items.length - 1, idx + 1); break;
        case 'ArrowLeft':  next = Math.max(0, idx - 1); break;
        case 'ArrowDown':  next = Math.min(items.length - 1, idx + cols); break;
        case 'ArrowUp':    next = Math.max(0, idx - cols); break;
        case 'Home':       next = 0; break;
        case 'End':        next = items.length - 1; break;
        case 'Enter':
        case ' ':
          if (document.activeElement && document.activeElement.click) {
            ev.preventDefault();
            document.activeElement.click();
          }
          return;
        default:
          return;
      }
      ev.preventDefault();
      for (var i = 0; i < items.length; ++i) items[i].tabIndex = i === next ? 0 : -1;
      items[next].focus();
    });
  }

  function gridColumns() {
    var grid = $('ac-grid');
    if (!grid) return 1;
    var w = grid.clientWidth || grid.getBoundingClientRect().width || 0;
    return Math.max(1, Math.floor((w + 10) / 182));
  }

  /* ---- airport list --------------------------------------------------- */

  function renderAirportList() {
    var list = $('ap-list');
    if (!list) return;
    var shown = filterAirports(APP.airports, APP.airportQuery);
    list.textContent = '';
    var frag = document.createDocumentFragment();

    for (var i = 0; i < shown.length; ++i) {
      frag.appendChild(airportRow(shown[i]));
    }
    list.appendChild(frag);

    var empty = $('ap-empty');
    if (empty) {
      empty.hidden = shown.length > 0;
      empty.textContent = APP.airports.length === 0
        ? 'No airports.json staged -- type the ICAO code in the Location fields below.'
        : 'No airport matches "' + APP.airportQuery + '".';
    }
    var count = $('ap-count');
    if (count) {
      count.textContent = APP.airports.length
        ? shown.length + ' of ' + APP.airports.length + ' airports'
        : 'no airport catalogue';
    }
    syncAirportSelection();
  }

  function airportRow(ap) {
    var row = el('div', {
      'class': 'ap-row',
      role: 'option',
      tabindex: '-1',
      'aria-selected': ap.icao === APP.state.airport ? 'true' : 'false',
      'data-icao': ap.icao,
      'aria-label': ap.icao + ', ' + ap.name + (ap.city ? ', ' + ap.city : '') +
                    ', ' + ap.runways.length + ' runways'
    });
    row.appendChild(el('span', { 'class': 'icao' }, ap.icao));
    var mid = el('span', { 'class': 'apname' });
    mid.appendChild(el('span', { 'class': 'n' }, ap.name));
    if (ap.city) mid.appendChild(el('span', { 'class': 'c' }, ap.city));
    row.appendChild(mid);
    row.appendChild(el('span', { 'class': 'rwycount' },
                       ap.runways.length ? ap.runways.length + ' rwy' : ''));
    row.addEventListener('click', function () { selectAirport(ap.icao); });
    return row;
  }

  function populateLocationDatalists() {
    var ap = null;
    for (var i = 0; i < APP.airports.length; ++i) {
      if (APP.airports[i].icao === APP.state.airport) { ap = APP.airports[i]; break; }
    }
    var rw = $('runway-list');
    var pk = $('parking-list');
    if (rw) {
      rw.textContent = '';
      if (ap) {
        for (var r = 0; r < ap.runways.length; ++r) {
          rw.appendChild(el('option', { value: ap.runways[r].id },
                            ap.runways[r].id + (lengthLabel(ap.runways[r])
                              ? '  (' + lengthLabel(ap.runways[r]) + ')' : '')));
        }
      }
    }
    if (pk) {
      pk.textContent = '';
      if (ap) {
        for (var p = 0; p < ap.parking.length; ++p) {
          pk.appendChild(el('option', { value: ap.parking[p].id }, ap.parking[p].name));
        }
      }
    }
    var dep = $('airport-detail');
    if (dep) {
      dep.textContent = ap
        ? ap.icao + ' \u2014 ' + ap.name + (ap.city ? ', ' + ap.city : '') +
          (ap.elevationFt !== null ? ' \u00b7 ' + ap.elevationFt + ' ft' : '')
        : '';
    }
  }

  /* ---- controls <-> state --------------------------------------------- */

  function syncControls() {
    var ac = $('ac-input');
    if (ac && ac.value !== APP.state.aircraft) ac.value = APP.state.aircraft;
    var ap = $('airport-input');
    if (ap && ap.value !== APP.state.airport) ap.value = APP.state.airport;
    var rw = $('runway-input');
    if (rw && rw.value !== APP.state.runway) rw.value = APP.state.runway;
    var pk = $('parking-input');
    if (pk && pk.value !== APP.state.parking) pk.value = APP.state.parking;
    var tod = $('timeofday');
    if (tod && tod.value !== APP.state.timeofday) tod.value = APP.state.timeofday;
    populateLocationDatalists();
  }

  function wireControls() {
    var ac = $('ac-input');
    if (ac) {
      ac.addEventListener('input', function () {
        APP.state.aircraft = str(ac.value);
        updateSummary(); saveNow(); syncAircraftSelection();
      });
    }
    var ap = $('airport-input');
    if (ap) {
      ap.addEventListener('input', function () {
        var v = str(ap.value).toUpperCase();
        if (v !== APP.state.airport) { APP.state.runway = ''; APP.state.parking = ''; }
        APP.state.airport = v;
        syncControls(); updateSummary(); saveNow(); syncAirportSelection();
      });
    }
    var rw = $('runway-input');
    if (rw) {
      rw.addEventListener('input', function () {
        APP.state.runway = str(rw.value).toUpperCase();
        updateSummary(); saveNow();
      });
    }
    var pk = $('parking-input');
    if (pk) {
      pk.addEventListener('input', function () {
        APP.state.parking = str(pk.value);
        updateSummary(); saveNow();
      });
    }
    var tod = $('timeofday');
    if (tod) {
      tod.addEventListener('change', function () {
        APP.state.timeofday = str(tod.value);
        updateSummary(); saveNow();
      });
    }
    var sort = $('ac-sort');
    if (sort) {
      sort.addEventListener('change', function () {
        APP.sort = sort.value;
        renderAircraftGrid();
      });
    }
    var q = $('ac-search');
    if (q) {
      q.addEventListener('input', function () {
        APP.aircraftQuery = q.value;
        renderAircraftGrid();
      });
    }
    var aq = $('ap-search');
    if (aq) {
      aq.addEventListener('input', function () {
        APP.airportQuery = aq.value;
        renderAirportList();
      });
    }
    var flyBtn = $('fly');
    if (flyBtn) flyBtn.addEventListener('click', fly);

    var copy = $('copy-argv');
    if (copy) {
      copy.addEventListener('click', function () {
        var text = $('argv-preview') ? $('argv-preview').textContent : '';
        try {
          if (global.navigator && global.navigator.clipboard) {
            global.navigator.clipboard.writeText(text);
          }
        } catch (e) { /* clipboard is a nicety */ }
        log('argv: ' + text);
      });
    }
  }

  function setTab(name) {
    APP.tab = name;
    var tabs = document.querySelectorAll('[role="tab"]');
    for (var i = 0; i < tabs.length; ++i) {
      var on = tabs[i].getAttribute('data-tab') === name;
      tabs[i].setAttribute('aria-selected', on ? 'true' : 'false');
      tabs[i].tabIndex = on ? 0 : -1;
    }
    var panes = document.querySelectorAll('[role="tabpanel"]');
    for (var j = 0; j < panes.length; ++j) {
      panes[j].hidden = panes[j].id !== 'pane-' + name;
    }
    if (name === 'airport' && APP.airportQuery === '') {
      // nothing to do; the list is already rendered
    }
  }

  function wireTabs() {
    var tabs = document.querySelectorAll('[role="tab"]');
    for (var i = 0; i < tabs.length; ++i) {
      (function (tab) {
        tab.addEventListener('click', function () { setTab(tab.getAttribute('data-tab')); });
        tab.addEventListener('keydown', function (ev) {
          if (ev.key !== 'ArrowRight' && ev.key !== 'ArrowLeft') return;
          ev.preventDefault();
          var all = Array.prototype.slice.call(
            document.querySelectorAll('[role="tab"]'));
          var k = all.indexOf(tab);
          var n = (k + (ev.key === 'ArrowRight' ? 1 : all.length - 1)) % all.length;
          all[n].focus();
          setTab(all[n].getAttribute('data-tab'));
        });
      })(tabs[i]);
    }
  }

  /* ---- catalogue loading ---------------------------------------------- */

  function fetchJSON(url) {
    return fetch(url, { cache: 'no-cache' }).then(function (res) {
      if (!res.ok) return { ok: false, status: res.status, url: url };
      return res.json().then(function (data) {
        return { ok: true, data: data, url: url };
      }).catch(function (e) {
        return { ok: false, error: 'invalid JSON: ' + e.message, url: url };
      });
    }).catch(function (e) {
      return { ok: false, error: String(e && e.message ? e.message : e), url: url };
    });
  }

  function loadCatalogues() {
    var catUrl = new URLSearchParams(location.search).get('catalogue') || 'catalogue.json';
    var apUrl = new URLSearchParams(location.search).get('airports') || 'airports.json';

    return Promise.all([fetchJSON(catUrl), fetchJSON(apUrl)]).then(function (r) {
      var cat = r[0], aps = r[1];

      if (cat.ok) {
        APP.catalogue = normalizeCatalogue(cat.data);
        APP.catalogueLoaded = true;
        log('catalogue: ' + APP.catalogue.count + ' aircraft from ' + cat.url, 'asset');
      } else {
        APP.catalogue = normalizeCatalogue(null);
        log('no catalogue staged (' + cat.url + ' -> ' +
            (cat.status || cat.error || 'unavailable') + '); falling back to free text', 'err');
      }

      if (aps.ok) {
        APP.airports = normalizeAirports(aps.data);
        log('airports: ' + APP.airports.length + ' from ' + aps.url, 'asset');
      } else {
        APP.airports = [];
        log('no airport catalogue (' + aps.url + ' -> ' +
            (aps.status || aps.error || 'unavailable') + ')', 'err');
      }

      var notice = $('catalogue-notice');
      if (notice) {
        notice.hidden = APP.catalogueLoaded;
        if (!APP.catalogueLoaded) {
          notice.textContent = 'No aircraft catalogue staged. Enter an aircraft id and ' +
            'an ICAO airport code below (e.g. c172r / EGKL), or run the catalogue ' +
            'build to stage catalogue.json + thumbnails/.';
        }
      }
      var manual = $('manual-note');
      if (manual) manual.hidden = APP.catalogueLoaded;

      renderAircraftGrid();
      renderAirportList();
      // Silent: re-apply only to mark the deep-linked card selected now that
      // the grid exists. init() already logged and applied it synchronously.
      translateDeepLink(true);
      syncControls();
      updateSummary();
    });
  }

  /* Deep links: ?aircraft=c172r&airport=EGKL&runway=09&timeofday=dawn
     Applied synchronously in init(), BEFORE the catalogue is fetched, so a Fly
     click that races the catalogue still boots the requested aircraft. */
  function translateDeepLink(quiet) {
    var qs;
    try { qs = new URLSearchParams(location.search); } catch (e) { return false; }
    var patch = {};
    var any = false;
    ['aircraft', 'airport', 'runway', 'parking', 'timeofday'].forEach(function (k) {
      if (qs.get(k)) { patch[k] = qs.get(k); any = true; }
    });
    if (!any) return false;
    var s = normalizeState(Object.assign({}, APP.state, patch));
    APP.state = s;
    if (!quiet) log('deep link applied: ' + describeState(s) + ' (saved state ignored)', 'asset');
    syncControls();
    return true;
  }

  /* ---- boot: terrain.js -> FGModule -> assets -> callMain(argv) -------- */

  function loadScript(src) {
    return new Promise(function (resolve, reject) {
      var s = document.createElement('script');
      s.src = src;
      s.async = true;
      s.onload = function () { resolve(src); };
      s.onerror = function () { reject(new Error('could not load ' + src)); };
      document.head.appendChild(s);
    });
  }

  function installAssets(mod, manifest) {
    var FS = mod.FS;
    try { FS.mkdir('/assets'); } catch (e) { /* already exists */ }

    var cache = null;
    var opening = null;
    try { opening = caches.open(CACHE_NAME); } catch (e) {
      log('Cache API unavailable: ' + e, 'err');
    }
    if (!opening) return Promise.resolve();

    return opening.then(function (c) { cache = c; }).then(function () {
      var files = (manifest && manifest.files) || [];
      var chain = Promise.resolve();
      var done = 0;
      files.forEach(function (file) {
        chain = chain.then(function () {
          var url = 'assets/' + file;
          var fetchOne = cache.match(url).then(function (hit) {
            if (hit) return hit.arrayBuffer().then(function (b) {
              return { bytes: new Uint8Array(b), source: 'cache' };
            });
            return null;
          }).catch(function () { return null; });

          return fetchOne.then(function (found) {
            if (found) return found;
            return fetch(url).then(function (res) {
              if (!res.ok) throw new Error('fetch ' + url + ' -> ' + res.status);
              return res.arrayBuffer().then(function (b) {
                var bytes = new Uint8Array(b);
                try { cache.put(url, new Response(bytes)); } catch (e) { /* best effort */ }
                return { bytes: bytes, source: 'network' };
              });
            });
          }).then(function (got) {
            FS.writeFile('/assets/' + file, got.bytes);
            ++done;
            log('asset ' + file + ' (' + got.bytes.length + ' B, ' + got.source + ')', 'asset');
            progress(0.55 + 0.4 * (done / files.length), 'streaming assets');
          });
        });
      });
      return chain;
    });
  }

  function startApplication(argv) {
    var canvas = $('canvas');
    progress(0.05, 'fetching wasm module');
    setStatus('loading wasm', 'warn');

    if (!global.crossOriginIsolated) {
      log('warning: page is not cross-origin isolated; pthreads/SharedArrayBuffer ' +
          'will fail. Serve with wasm/serve.py so COOP/COEP are sent.', 'err');
    }

    return global.FGModule({
      canvas: canvas,
      print: function (t) { log(t); },
      printErr: function (t) { log(t, 'err'); },
      locateFile: function (p) { return p; }
    }).then(function (mod) {
      progress(0.5, 'loading assets');
      return fetch('assets.json').then(function (res) {
        if (!res.ok) {
          log('no assets.json; expecting preloaded assets', 'err');
          return { files: [] };
        }
        return res.json();
      }).catch(function (e) {
        log('manifest fetch failed: ' + e, 'err');
        return { files: [] };
      }).then(function (manifest) {
        return installAssets(mod, manifest);
      }).then(function () {
        progress(0.98, 'starting');
        showBootOverlay(false);

        if (!argv.some(function (a) { return a.indexOf('--runway=') === 0; })) {
          // Known risk: with no --runway the sim scores every runway at the
          // airport before it can place the aircraft. Surface that instead of
          // looking hung.
          setStatus('choosing runway', 'warn');
          log('no --runway given: the sim is choosing the active runway ' +
              '(this can take up to ~6 s while airport metadata loads)', 'err');
        } else {
          setStatus('running', 'ok');
        }

        var setup = $('setup');
        var stage = $('stage');
        if (setup) setup.hidden = true;
        if (stage) stage.hidden = false;
        canvas && canvas.focus && canvas.focus();

        try {
          mod.callMain(argv);
        } catch (e) {
          // Emscripten throws ExitStatus when main() returns; that is normal.
          log('callMain returned: ' + (e && e.message ? e.message : e), 'asset');
        }

        if (!argv.some(function (a) { return a.indexOf('--runway=') === 0; })) {
          setTimeout(function () {
            if (APP.booted) setStatus('running', 'ok');
          }, CHOOSING_RUNWAY_MS + 3000);
        }
      });
    });
  }

  function fly() {
    if (APP.booting || APP.booted) return;

    var argv;
    try {
      argv = buildArgs(APP.state);
    } catch (e) {
      setStatus('invalid selection', 'bad');
      log(e.message + ' -- fix the value (spaces are not allowed in an option value)', 'err');
      return;
    }

    // Validate the free-text airport code the same way options.cxx expects it.
    if (APP.state.airport && !/^[A-Z0-9]{3,5}$/.test(APP.state.airport)) {
      setStatus('invalid airport', 'bad');
      log('airport "' + APP.state.airport + '" is not a 3-5 character ICAO code', 'err');
      return;
    }

    APP.booting = true;
    updateSummary();
    showBootOverlay(true);
    progress(0.02, 'loading terrain.js');
    setStatus('loading', 'warn');
    saveNow();

    // Must wrap the WebGL prototypes before FGModule creates the context.
    if (wantsGlcheck()) installGlTracer();

    log('--- launching ---');
    log('argv: ' + (argv.length ? argv.join(' ') : '(none)'), 'asset');
    log('state: ' + JSON.stringify(APP.state), 'asset');

    loadScript('terrain.js').then(function () {
      if (typeof global.FGModule !== 'function') {
        throw new Error('terrain.js loaded but FGModule is not defined ' +
                        '(is this a -sMODULARIZE build with -sEXPORT_NAME=FGModule?)');
      }
      return startApplication(argv);
    }).then(function () {
      APP.booted = true;
      APP.booting = false;
      updateSummary();
    }).catch(function (e) {
      APP.booting = false;
      var msg = e && e.message ? e.message : String(e);
      var missing = /could not load terrain\.js|404/.test(msg);
      setStatus(missing ? 'no wasm build' : 'failed', 'bad');
      log('boot failed: ' + msg, 'err');
      if (missing) {
        log('terrain.js / terrain.wasm are not staged next to this page yet. ' +
            'Your selections were saved; reload after the build is served.', 'err');
      }
      showBootOverlay(false);
      updateSummary();
    });
  }

  /* ---- selftest ------------------------------------------------------- */

  function wantsSelftest() {
    try {
      return new URLSearchParams(location.search).get('selftest') === '1';
    } catch (e) {
      return false;
    }
  }

  function wantsAutofly() {
    try {
      return new URLSearchParams(location.search).get('autofly') === '1';
    } catch (e) {
      return false;
    }
  }

  function runSelftestInPage() {
    var result = runSelftest();
    log('LAUNCHER SELFTEST fixtures: ' + FIXTURE_AIRCRAFT.length + ' aircraft, ' +
        FIXTURE_AIRPORTS.length + ' airports');
    for (var i = 0; i < result.lines.length; ++i) {
      log(result.lines[i].text, result.lines[i].cls);
    }
    log('argv example: ' + buildArgs({
      aircraft: 'c172r', airport: 'EGKL', runway: '09', timeofday: 'noon'
    }).join(' '), 'asset');
    if (result.ok) {
      log('LAUNCHER SELFTEST OK');
      setStatus('selftest ok', 'ok');
    } else {
      log('LAUNCHER SELFTEST FAILED: ' + result.failures.length + ' failure(s)');
      setStatus('selftest failed', 'bad');
    }
    global.__fgLauncherSelftest = result;
    return result;
  }

  /* ---- init ----------------------------------------------------------- */

  function init() {
    linesEl = $('lines');
    statusEl = $('status');
    bootOverlay = $('boot-overlay');
    barFill = document.querySelector('#bar i');
    pctEl = $('pct');
    bootLabel = $('bootlabel');

    if (wantsSelftest()) {
      var notice = $('catalogue-notice');
      if (notice) {
        notice.hidden = false;
        notice.textContent = 'Selftest mode: no catalogue is fetched and the wasm module ' +
                             'is not started. Run without ?selftest=1 to fly.';
      }
      // The UI stays usable; selftest never boots the module.
      var flyBtn = $('fly');
      if (flyBtn) flyBtn.disabled = true;
      wireTabs();
      setTab('aircraft');
      runSelftestInPage();
      return;
    }

    APP.storage = getStorage();
    APP.state = loadState(APP.storage);

    // Time-of-day select is built from the documented choices.
    var tod = $('timeofday');
    if (tod) {
      var labels = {
        '': 'Sim default (noon)', dawn: 'Dawn', morning: 'Morning', noon: 'Noon',
        afternoon: 'Afternoon', dusk: 'Dusk', evening: 'Evening', midnight: 'Midnight'
      };
      TIMEOFDAY_CHOICES.forEach(function (v) {
        tod.appendChild(el('option', { value: v }, labels[v] || v));
      });
    }

    wireTabs();
    wireControls();
    wireGridKeys($('ac-grid'), '.ac-card', gridColumns);
    wireGridKeys($('ap-list'), '.ap-row', function () { return 1; });

    setTab('aircraft');
    // Apply ?aircraft=&airport=&runway=&parking=&timeofday= now that the
    // time-of-day <select> has options, and BEFORE the catalogue fetch can
    // resolve: a Fly click that races the fetch must still honour the link.
    translateDeepLink();
    syncControls();
    updateSummary();
    setStatus('ready');

    if (!global.crossOriginIsolated) {
      log('note: not cross-origin isolated (fine until you press Fly); use wasm/serve.py', 'err');
    }

    loadCatalogues().catch(function (e) {
      log('catalogue load failed: ' + (e && e.message ? e.message : e), 'err');
    }).then(function () {
      // ?autofly=1 boots without a click so a headless CI run can prove the
      // launcher -> callMain(argv) path. The deep link above already applied
      // any ?aircraft=/?airport= values, so this just presses Fly for us.
      if (wantsAutofly()) {
        log('autofly: booting without a click (headless CI)', 'asset');
        fly();
      }
    });
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', init);
  } else {
    init();
  }
})(typeof globalThis !== 'undefined' ? globalThis : this);
