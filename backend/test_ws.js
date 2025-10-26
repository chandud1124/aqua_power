const WebSocket = require('ws');
console.log('Attempting to connect to ws://localhost:3001');
const ws = new WebSocket('ws://localhost:3001');
let connected = false;
ws.on('open', () => {
  console.log('Connected successfully!');
  connected = true;
  ws.close();
});
ws.on('message', (data) => {
  console.log('Received:', data.toString());
});
ws.on('error', (error) => {
  console.error('Connection error:', error.message || error);
});
ws.on('close', (code, reason) => {
  console.log('Connection closed:', code, reason.toString());
  process.exit(connected ? 0 : 1);
});
setTimeout(() => {
  if (!connected) {
    console.log('Connection timeout');
    ws.close();
    process.exit(1);
  }
}, 3000);