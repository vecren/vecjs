import {parseUrl, parseForm, encodeForm} from 'host:node';

export class URLSearchParams {
  constructor(input = '') {
    this._pairs = [];
    if (typeof input === 'string') {
      const flat = Array.from(parseForm(input.startsWith('?') ? input.slice(1) : input));
      for (let i = 0; i < flat.length; i += 2) this._pairs.push([flat[i], flat[i + 1]]);
    } else if (input instanceof URLSearchParams) {
      this._pairs = input._pairs.map(pair => pair.slice());
    } else if (Array.isArray(input)) {
      this._pairs = input.map(pair => {if (pair.length !== 2) throw new TypeError('invalid query pair'); return pair.map(String);});
    } else {
      this._pairs = Object.entries(input).map(([name, value]) => [name, String(value)]);
    }
  }
  append(name, value) { if (this._pairs.length >= 256) throw new RangeError('query field limit exceeded'); this._pairs.push([String(name), String(value)]); }
  get(name) { const pair = this._pairs.find(pair => pair[0] === String(name)); return pair ? pair[1] : null; }
  getAll(name) { return this._pairs.filter(pair => pair[0] === String(name)).map(pair => pair[1]); }
  has(name) { return this._pairs.some(pair => pair[0] === String(name)); }
  delete(name) { this._pairs = this._pairs.filter(pair => pair[0] !== String(name)); }
  set(name, value) { name = String(name); let position = this._pairs.findIndex(pair => pair[0] === name); if (position < 0) this.append(name, value); else { this._pairs[position][1] = String(value); this._pairs = this._pairs.filter((pair, i) => pair[0] !== name || i === position); } }
  entries() { return this._pairs.map(pair => pair.slice())[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
  toString() { return encodeForm(this._pairs.flat()); }
}

export class URL {
  constructor(input, base) {
    const parsed = parseUrl(String(input), base === undefined ? undefined : String(base));
    for (const key of Object.keys(parsed)) Object.defineProperty(this, key, {value: parsed[key], enumerable: true});
    Object.defineProperty(this, 'searchParams', {value: new URLSearchParams(parsed.search), enumerable: true});
    Object.freeze(this);
  }
  toString() { return this.href; }
  toJSON() { return this.href; }
}
export default {URL, URLSearchParams};
