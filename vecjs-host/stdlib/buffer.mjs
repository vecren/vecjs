import {encodeUTF8, decodeUTF8} from 'host:node';

const maximum = 8 * 1024 * 1024;
function unsupported() { const error = new Error('unsupported buffer encoding'); error.code = 'ERR_NOT_SUPPORTED'; throw error; }

export class Buffer extends Uint8Array {
  constructor(value, offset, length) {
    if (typeof value === 'number' && (!Number.isSafeInteger(value) || value < 0 || value > maximum)) throw new RangeError('buffer limit exceeded');
    if (value instanceof ArrayBuffer && value.byteLength > maximum) throw new RangeError('buffer limit exceeded');
    super(value, offset, length);
    if (this.byteLength > maximum) throw new RangeError('buffer limit exceeded');
  }
  static from(value, encodingOrOffset, length) {
    if (typeof value === 'string') {
      const encoding = encodingOrOffset ?? 'utf8';
      if (encoding !== 'utf8' && encoding !== 'utf-8') unsupported();
      return new Buffer(encodeUTF8(value));
    }
    if (value instanceof ArrayBuffer) return new Buffer(value, encodingOrOffset, length);
    if (value instanceof Uint8Array || Array.isArray(value)) return new Buffer(value);
    throw new TypeError('unsupported buffer input');
  }
  static alloc(size, fill = 0) { const value = new Buffer(size); value.fill(fill); return value; }
  static isBuffer(value) { return value instanceof Buffer; }
  static byteLength(value, encoding = 'utf8') { return typeof value === 'string' ? Buffer.from(value, encoding).length : value.byteLength; }
  static concat(list, length) {
    if (!Array.isArray(list) || !list.every(value => value instanceof Uint8Array)) throw new TypeError('buffers must be an array');
    const total = length ?? list.reduce((sum, value) => sum + value.length, 0);
    const value = new Buffer(total);
    let position = 0;
    for (const part of list) {
      const count = Math.min(part.length, total - position);
      if (count <= 0) break;
      value.set(part.subarray(0, count), position);
      position += count;
    }
    return value;
  }
  toString(encoding = 'utf8', start = 0, end = this.length) {
    const value = this.subarray(Math.max(0, Math.trunc(start)), Math.max(0, Math.trunc(end)));
    if (encoding === 'utf8' || encoding === 'utf-8') return decodeUTF8(value);
    if (encoding === 'hex') { let result = ''; for (const byte of value) result += byte.toString(16).padStart(2, '0'); return result; }
    if (encoding === 'base64url') {
      const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_';
      let result = '';
      for (let i = 0; i < value.length; i += 3) {
        const a = value[i], b = value[i + 1], c = value[i + 2];
        result += alphabet[a >> 2] + alphabet[((a & 3) << 4) | ((b ?? 0) >> 4)];
        if (i + 1 < value.length) result += alphabet[((b & 15) << 2) | ((c ?? 0) >> 6)];
        if (i + 2 < value.length) result += alphabet[c & 63];
      }
      return result;
    }
    unsupported();
  }
}
export default {Buffer};
