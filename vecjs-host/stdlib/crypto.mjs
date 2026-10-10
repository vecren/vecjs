import {digestMd5} from 'host:node';
import {Buffer} from 'node:buffer';

class Hash {
  constructor(algorithm) {
    if (algorithm !== 'md5') { const error = new Error('unsupported hash algorithm'); error.code = 'ERR_NOT_SUPPORTED'; throw error; }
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
    if (encoding !== 'hex') { const error = new Error('only hex digests are supported'); error.code = 'ERR_NOT_SUPPORTED'; throw error; }
    this._closed = true;
    const digest = digestMd5(Buffer.concat(this._parts));
    this._parts = [];
    return digest;
  }
}
export function createHash(algorithm) { return new Hash(algorithm); }
export default {createHash};
