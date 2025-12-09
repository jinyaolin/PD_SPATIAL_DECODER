const net = require('net');

const PORT = 3000;
const HOST = '0.0.0.0';

const sockets = [];

const server = net.createServer((socket) => {
    const addr = `${socket.remoteAddress}:${socket.remotePort}`;
    console.log(`[Server] Client connected: ${addr}`);

    // Disable Nagle's algorithm for low latency
    socket.setNoDelay(true);

    sockets.push(socket);

    socket.on('data', (data) => {
        // Broadcast data to all other connected clients
        sockets.forEach((s) => {
            if (s !== socket && !s.destroyed) {
                // Congestion Control:
                // If the client's write buffer is full (client is lagging), DROP the data.
                // 8192 bytes is fairly small (~40ms at 44.1k/float), keeping it 'real-time'.
                if (s.writableLength > 8192) {
                    // Drop packet to let client catch up
                    return;
                }

                s.write(data);
            }
        });
    });

    socket.on('end', () => {
        console.log(`[Server] Client disconnected: ${addr}`);
        removeSocket(socket);
    });

    socket.on('error', (err) => {
        console.error(`[Server] Error on ${addr}: ${err.message}`);
        removeSocket(socket);
    });
});

function removeSocket(socket) {
    const index = sockets.indexOf(socket);
    if (index !== -1) {
        sockets.splice(index, 1);
    }
}

server.listen(PORT, HOST, () => {
    console.log(`[Server] TCP Relay Server listening on ${HOST}:${PORT}`);
});
