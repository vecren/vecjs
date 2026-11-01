import {client, ClientRequest, IncomingMessage, CookieJar} from 'host:http-client';
const http = client('http:');
export const request = http.request;
export const get = http.get;
export {ClientRequest, IncomingMessage, CookieJar};
export default http;
