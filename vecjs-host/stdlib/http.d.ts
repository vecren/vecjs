export interface AbortSignalLike {
  readonly aborted: boolean;
  addEventListener(name: 'abort', listener: () => void, options?: {once?: boolean}): void;
  removeEventListener(name: 'abort', listener: () => void): void;
}
export interface RequestOptions {
  method?: string;
  headers?: Record<string, string | string[]> | string[];
  signal?: AbortSignalLike;
  cookieJar?: CookieJar;
}
export class EventEmitter {
  on(name: string, listener: (...args: unknown[]) => void): this;
  once(name: string, listener: (...args: unknown[]) => void): this;
  off(name: string, listener: (...args: unknown[]) => void): this;
  emit(name: string, ...args: unknown[]): boolean;
}
export class IncomingMessage extends EventEmitter implements AsyncIterable<Uint8Array> {
  readonly statusCode: number;
  readonly statusMessage: string;
  readonly httpVersion: string;
  readonly rawHeaders: string[];
  readonly cacheInfo: Readonly<{requested: number; received: number; originReceived: number; cached: boolean; validated: boolean}>;
  readonly headers: Record<string, string | string[]>;
  readonly rawTrailers: string[];
  readonly trailers: Record<string, string | string[]>;
  readonly complete: boolean;
  readonly destroyed: boolean;
  pause(): this;
  resume(): this;
  destroy(error?: Error): this;
  [Symbol.asyncIterator](): AsyncIterator<Uint8Array>;
}
export class ClientRequest extends EventEmitter {
  readonly destroyed: boolean;
  readonly writableEnded: boolean;
  setHeader(name: string, value: string | string[]): this;
  getHeader(name: string): string | string[] | undefined;
  removeHeader(name: string): void;
  write(data: string | Uint8Array, encoding?: 'utf8' | 'utf-8'): true;
  end(data?: string | Uint8Array, encoding?: 'utf8' | 'utf-8'): this;
  destroy(error?: Error): this;
}
export function request(url: string, options?: RequestOptions, callback?: (response: IncomingMessage) => void): ClientRequest;
export function get(url: string, options?: RequestOptions, callback?: (response: IncomingMessage) => void): ClientRequest;

/** Scoped in-memory cookies; allowed parent domains must be explicit. */
export class CookieJar {
  constructor(options?: {domains?: string[]});
  setCookie(url: string, setCookie: string): string;
  getCookieString(url: string): string;
  close(): void;
}
