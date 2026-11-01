import {client, ClientRequest, IncomingMessage, CookieJar} from 'host:http-client';
const https = client('https:');
export const request = https.request;
export const get = https.get;
export {ClientRequest, IncomingMessage, CookieJar};
export default https;
