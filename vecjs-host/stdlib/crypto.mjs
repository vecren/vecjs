import {digestMd5, digestSha256, randomBytes as secureBytes} from 'host:node';
import {Buffer} from 'node:buffer';

class Hash {
  constructor(algorithm) {
    if (!['md5', 'sha256'].includes(algorithm)) { const error = new Error('unsupported hash algorithm'); error.code = 'ERR_NOT_SUPPORTED'; throw error; }
    this._algorithm = algorithm;
    this._parts = [];
    this._bytes = 0;
    this._closed = false;
  }
  update(input, encoding = 'utf8') {
    if (this._closed) throw new Error('hash already finalized');
    const bytes = Buffer.from(input, encoding);
    if (this._bytes + bytes.length > 8 * 1024 * 1024) throw new RangeError('hash input limit exceeded');
    this._parts.push(bytes);
    this._bytes += bytes.length;
    return this;
  }
  digest(encoding) {
    if (this._closed) throw new Error('hash already finalized');
    if (encoding !== undefined && !['hex', 'base64url'].includes(encoding)) { const error = new Error('unsupported digest encoding'); error.code = 'ERR_NOT_SUPPORTED'; throw error; }
    this._closed = true;
    const input = Buffer.concat(this._parts);
    const digest = this._algorithm === 'md5' ? Buffer.from(digestMd5(input).match(/../g).map(value => parseInt(value, 16))) : Buffer.from(digestSha256(input));
    this._parts = [];
    return encoding === undefined ? digest : digest.toString(encoding);
  }
}
export function createHash(algorithm) { return new Hash(algorithm); }
export function randomBytes(size) { return Buffer.from(secureBytes(size)); }
export default {createHash, randomBytes};
