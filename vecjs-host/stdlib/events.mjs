export class EventEmitter {
  constructor() { this._listeners = new Map(); }
  on(name, listener) {
    if (typeof listener !== 'function') throw new TypeError('listener must be a function');
    const listeners = this._listeners.get(name) ?? [];
    listeners.push(listener);
    this._listeners.set(name, listeners);
    return this;
  }
  addListener(name, listener) { return this.on(name, listener); }
  once(name, listener) {
    const wrapped = (...args) => { this.off(name, wrapped); listener.apply(this, args); };
    wrapped.listener = listener;
    return this.on(name, wrapped);
  }
  off(name, listener) {
    const listeners = this._listeners.get(name);
    if (!listeners) return this;
    for (let i = listeners.length - 1; i >= 0; --i) {
      if (listeners[i] === listener || listeners[i].listener === listener) {
        listeners.splice(i, 1);
        break;
      }
    }
    if (!listeners.length) this._listeners.delete(name);
    return this;
  }
  removeListener(name, listener) { return this.off(name, listener); }
  removeAllListeners(name) {
    if (arguments.length) this._listeners.delete(name);
    else this._listeners.clear();
    return this;
  }
  listenerCount(name) { return this._listeners.get(name)?.length ?? 0; }
  emit(name, ...args) {
    const listeners = this._listeners.get(name);
    if (!listeners?.length) {
      if (name === 'error') throw args[0] instanceof Error ? args[0] : new Error(String(args[0]));
      return false;
    }
    for (const listener of listeners.slice()) listener.apply(this, args);
    return true;
  }
}
export default EventEmitter;
