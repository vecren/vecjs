import {EventEmitter} from 'node:events';
import {Buffer} from 'node:buffer';
import {URL} from 'node:url';
import {begin, next, cancel, release, fatal, cookieCreate, cookieAccess, cookieClose} from 'host:http';

function unsupported(name) { const error = new Error(`unsupported HTTP capability: ${name}`); error.code = 'ERR_NOT_SUPPORTED'; throw error; }
function transportError(code) { const error = new Error(String(code)); error.code = String(code); return error; }
function headers(raw) {
  const result = Object.create(null);
  for (let i = 0; i < raw.length; i += 2) {
    const name = raw[i].toLowerCase();
    const value = raw[i + 1];
    if (name === 'set-cookie') { (result[name] ??= []).push(value); continue; }
    result[name] = result[name] === undefined ? value : `${result[name]}${name === 'cookie' ? '; ' : ', '}${value}`;
  }
  return result;
}

export class CookieJar {
  constructor({domains = []} = {}) { this._id = cookieCreate(domains); }
  setCookie(url, value) { if (this._id === null) throw new Error('cookie jar is closed'); return cookieAccess(this._id, String(url), String(value)); }
  getCookieString(url) { if (this._id === null) throw new Error('cookie jar is closed'); return cookieAccess(this._id, String(url), null); }
  close() { if (this._id !== null) cookieClose(this._id); this._id = null; }
}

export class IncomingMessage extends EventEmitter {
  constructor(request, head) {
    super();
    this.req = request;
    this.statusCode = head.statusCode;
    this.statusMessage = head.statusMessage;
    this.httpVersion = head.httpVersion;
    this.rawHeaders = head.rawHeaders;
    this.cacheInfo = Object.freeze(head.cacheInfo);
    this.headers = headers(head.rawHeaders);
    this.rawTrailers = [];
    this.trailers = Object.create(null);
    this.complete = false;
    this.destroyed = false;
    this._mode = null;
    this._paused = false;
    this._resume = null;
  }
  async _next() {
    if (this.complete || this.destroyed) return {done: true};
    let part;
    try { part = await new Promise((resolve, reject) => next(this.req._id, resolve, reject)); }
    catch (code) {
      if (!this.destroyed) this.destroy(transportError(code));
      throw transportError(code);
    }
    if (this.destroyed) return {done: true};
    if (part.eof) {
      this.complete = true;
      this.rawTrailers = part.rawTrailers;
      this.trailers = headers(part.rawTrailers);
      release(this.req._id);
      this.emit('end');
      this.emit('close');
      this.req._close();
      return {done: true};
    }
    return {value: Buffer.from(part), done: false};
  }
  [Symbol.asyncIterator]() {
    if (this._mode) throw new Error('response already has a consumer');
    this._mode = 'iterator';
    return {next: () => this._next(), return: async () => { this.destroy(); return {done: true}; }, [Symbol.asyncIterator]() {return this;}};
  }
  on(name, listener) {
    super.on(name, listener);
    if (name === 'data') this._flow();
    return this;
  }
  _flow() {
    if (this._mode === 'iterator') throw new Error('response already has a consumer');
    if (this._mode === 'flow') return;
    this._mode = 'flow';
    Promise.resolve().then(async () => {
      while (!this.complete && !this.destroyed) {
        if (this._paused) await new Promise(resolve => {this._resume = resolve;});
        if (this.destroyed) break;
        const part = await this._next();
        if (part.done) break;
        if (this._paused) await new Promise(resolve => {this._resume = resolve;});
        if (!this.destroyed) this.emit('data', part.value);
      }
    }).catch(() => fatal());
  }
  pause() { this._paused = true; return this; }
  resume() { this._paused = false; const resume = this._resume; this._resume = null; if (resume) resume(); this._flow(); return this; }
  destroy(error) {
    if (this.destroyed || this.complete) return this;
    this.destroyed = true;
    cancel(this.req._id);
    release(this.req._id);
    const resume = this._resume; this._resume = null; if (resume) resume();
    if (error) this.emit('error', error);
    this.emit('close');
    this.req._close();
    return this;
  }
  pipe() { unsupported('pipe'); }
  setTimeout() { unsupported('socket inactivity timeout'); }
}

export class ClientRequest extends EventEmitter {
  constructor(input, options = {}, callback) {
    super();
    for (const key of Object.keys(options)) {
      if (!['method', 'headers', 'signal', 'cookieJar'].includes(key)) unsupported(key);
    }
    if (options.cookieJar !== undefined && (!(options.cookieJar instanceof CookieJar) || options.cookieJar._id === null)) throw new TypeError('invalid cookie jar');
    this._cookieJar = options.cookieJar;
    this._url = new URL(input);
    this.method = options.method ?? 'GET';
    this._headers = new Map();
    this._parts = [];
    this._bytes = 0;
    this._id = null;
    this._response = null;
    this._closed = false;
    this.destroyed = false;
    this.writableEnded = false;
    if (Array.isArray(options.headers)) {
      if (options.headers.length % 2) throw new TypeError('invalid headers');
      for (let i = 0; i < options.headers.length; i += 2) this.setHeader(options.headers[i], options.headers[i + 1]);
    } else {
      for (const name of Object.keys(options.headers ?? {})) this.setHeader(name, options.headers[name]);
    }
    if (callback) this.once('response', callback);
    this._signal = options.signal;
    this._abort = () => this.destroy(transportError('ABORT_ERR'));
    if (this._signal) {
      this._signal.addEventListener('abort', this._abort, {once: true});
      if (this._signal.aborted) Promise.resolve().then(this._abort);
    }
  }
  on(name, listener) {
    if (['finish', 'drain', 'socket', 'timeout', 'upgrade', 'continue', 'information'].includes(name)) unsupported(name);
    return super.on(name, listener);
  }
  setHeader(name, value) {
    if (this.writableEnded) throw new Error('headers already sent');
    if (typeof name !== 'string' || !/^[!#$%&'*+.^_`|~0-9A-Za-z-]+$/.test(name)) throw new TypeError('invalid header name');
    const values = Array.isArray(value) ? value.map(String) : [String(value)];
    if (values.some(field => !/^[\t\x20-\x7e]*$/.test(field))) throw new TypeError('only ASCII header values are supported');
    this._headers.set(name.toLowerCase(), {name, values});
    return this;
  }
  getHeader(name) { const header = this._headers.get(String(name).toLowerCase()); return header?.values.length === 1 ? header.values[0] : header?.values.slice(); }
  removeHeader(name) { if (this.writableEnded) throw new Error('headers already sent'); this._headers.delete(String(name).toLowerCase()); }
  write(chunk, encoding = 'utf8', callback) {
    if (callback || typeof encoding === 'function') unsupported('write callback');
    if (this.writableEnded || this.destroyed) throw new Error('request is closed');
    const bytes = Buffer.from(chunk, encoding);
    if (this._bytes + bytes.length > 256 * 1024) throw new RangeError('request body limit exceeded');
    this._parts.push(Buffer.from(bytes));
    this._bytes += bytes.length;
    return true;
  }
  end(chunk, encoding = 'utf8', callback) {
    if (callback || typeof chunk === 'function' || typeof encoding === 'function') unsupported('end callback');
    if (this.writableEnded || this.destroyed) return this;
    if (this._cookieJar?._id === null) throw new Error('cookie jar is closed');
    if (chunk !== undefined) this.write(chunk, encoding);
    this.writableEnded = true;
    const rawHeaders = [];
    for (const header of this._headers.values()) for (const value of header.values) rawHeaders.push(header.name, value);
    const body = this._parts.length ? Buffer.concat(this._parts) : null;
    this._parts = [];
    new Promise((resolve, reject) => { this._id = begin(this._url.href, this.method, rawHeaders, body, resolve, reject, this._cookieJar?._id ?? null); }).then(head => {
      if (this.destroyed) { release(this._id); return; }
      this._response = new IncomingMessage(this, head);
      this.emit('response', this._response);
    }, code => {
      if (this._id !== null) release(this._id);
      if (!this.destroyed) { this.destroyed = true; this.emit('error', transportError(code)); this._close(); }
    }).catch(() => fatal());
    return this;
  }
  _close() {
    if (this._closed) return;
    this._closed = true;
    if (this._signal) this._signal.removeEventListener('abort', this._abort);
    this.emit('close');
  }
  destroy(error) {
    if (this.destroyed || this._closed) return this;
    this.destroyed = true;
    this._parts = [];
    if (this._id !== null) cancel(this._id);
    if (this._response) this._response.destroy(error);
    else Promise.resolve().then(() => { if (error) this.emit('error', error); this._close(); });
    return this;
  }
  setTimeout() { unsupported('socket inactivity timeout'); }
  flushHeaders() { unsupported('streaming upload'); }
}

export function client(protocol) {
  function request(input, options, callback) {
    if (typeof options === 'function') {callback = options; options = {};}
    const url = new URL(input);
    if (url.protocol !== protocol) throw new TypeError('invalid HTTP protocol');
    return new ClientRequest(url.href, options ?? {}, callback);
  }
  function get(input, options, callback) { const value = request(input, options, callback); value.end(); return value; }
  return {request, get};
}
