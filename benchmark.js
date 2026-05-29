const http = require('http');

const url = 'http://127.0.0.1:8085/';
const concurrency = 200; // Concurrency level (active connections)
const duration = 10; // Test duration in seconds

let totalRequests = 0;
let successfulRequests = 0;
let failedRequests = 0;
const latencies = [];
let running = true;
let activeRequests = 0;

function sendRequest() {
  if (!running) return;

  activeRequests++;
  const startTime = Date.now();

  const req = http.get(url, {
    agent: false, // Disable connection pooling/Keep-Alive (forces new connection per request)
    headers: {
      'Connection': 'close'
    }
  }, (res) => {
    let data = '';
    res.on('data', (chunk) => { data += chunk; });
    res.on('end', () => {
      latencies.push(Date.now() - startTime);
      successfulRequests++;
      totalRequests++;
      activeRequests--;
      sendRequest(); // Send next request to maintain concurrency
    });
  });

  req.on('error', (err) => {
    failedRequests++;
    totalRequests++;
    activeRequests--;
    sendRequest(); // Send next request to maintain concurrency
  });

  req.end();
}

console.log(`Running benchmark on ${url} for ${duration}s with concurrency ${concurrency}...`);

// Start initial batch of requests
for (let i = 0; i < concurrency; i++) {
  sendRequest();
}

setTimeout(() => {
  running = false;
  console.log('\n--- Results ---');
  console.log(`Total Requests: ${totalRequests}`);
  console.log(`Successful: ${successfulRequests}`);
  console.log(`Errors: ${failedRequests} (${totalRequests > 0 ? ((failedRequests / totalRequests) * 100).toFixed(2) : 0}%)`);
  
  if (latencies.length > 0) {
    latencies.sort((a, b) => a - b);
    const p50 = latencies[Math.floor(latencies.length * 0.5)];
    const p90 = latencies[Math.floor(latencies.length * 0.9)];
    const p99 = latencies[Math.floor(latencies.length * 0.99)];
    const avg = latencies.reduce((a, b) => a + b, 0) / latencies.length;
    console.log(`Throughput: ${(successfulRequests / duration).toFixed(2)} req/sec`);
    console.log(`Avg Latency: ${avg.toFixed(2)} ms`);
    console.log(`p50 Latency: ${p50} ms`);
    console.log(`p90 Latency: ${p90} ms`);
    console.log(`p99 Latency: ${p99} ms`);
  }
}, duration * 1000);
