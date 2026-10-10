import {client, ClientRequest, IncomingMessage} from 'host:http-client';
const https = client('https:');
export const request = https.request;
export const get = https.get;
export {ClientRequest, IncomingMessage};
export default https;
