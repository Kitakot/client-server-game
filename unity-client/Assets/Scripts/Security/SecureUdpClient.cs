using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;

public sealed class SecureUdpClient : IDisposable{
    private static class Native{
        private const string Dll = "game_security";
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
        internal static extern IntPtr sg_create(int server, byte[] key);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
        internal static extern void sg_destroy(IntPtr ctx);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
        internal static extern int sg_ready(IntPtr ctx);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
        internal static extern int sg_retry(IntPtr ctx, [Out] byte[] output, int capacity);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
        internal static extern int sg_input(IntPtr ctx, byte[] data, int size, [Out] byte[] output, int capacity, out int action);
        [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
        internal static extern int sg_seal(IntPtr ctx, byte[] data, int size, [Out] byte[] output, int capacity);
    }
    private UdpClient wire;
    private IntPtr ctx;
    private readonly Queue<byte[]> received = new Queue<byte[]>();
    private readonly Stopwatch age = Stopwatch.StartNew();
    private double retryAt;
    public IPEndPoint Server{
        get;
        private set;
    }
    public string Status{
        get;
        private set;
    } = "Handshaking";
    public bool Ready{get{
            return
                ctx != IntPtr.Zero &&
                Native.sg_ready(ctx) == 1;
        }
    }
    public int Available{
        get{
            return received.Count;
        }
    }
    public SecureUdpClient(string host, int port, string publicKeyHex){
        try{
            if (port < 1 || port > 65535){
                throw new ArgumentException(
                    "Invalid UDP port");
            }
            if (
                publicKeyHex == null ||
                publicKeyHex.Trim().Length != 64){
                throw new ArgumentException(
                    "Set the trusted 64-hex-character " +
                    "server public key");
            }
            string hex = publicKeyHex.Trim();
            byte[] pin = new byte[32];
            for (int i = 0; i < pin.Length; i++){
                pin[i] = Convert.ToByte(
                    hex.Substring(i * 2, 2),
                    16);
            }
            IPAddress chosen = null;
            foreach (
                IPAddress ip in
                Dns.GetHostAddresses(host)){
                if (
                    ip.AddressFamily ==
                    AddressFamily.InterNetwork)
                {
                    chosen = ip;
                    break;
                }
            }
            if (chosen == null){
                throw new ArgumentException(
                    "No IPv4 address for server");
            }
            Server = new IPEndPoint(chosen,port);
            ctx = Native.sg_create(0, pin);
            if (ctx == IntPtr.Zero){
                throw new InvalidOperationException(
                    "Crypto initialization failed");
            }
            wire = new UdpClient(
                new IPEndPoint(
                    IPAddress.Any,
                    0));
            wire.Client.Blocking = false;
        }
        catch{
            Close();
            throw;
        }
    }

    public void Pump(){
        if (
            ctx == IntPtr.Zero ||
            wire == null){
            return;
        }
        try{
            double limit = Ready ? 600 : 10;
            if (age.Elapsed.TotalSeconds >= limit){
                Status =
                    "Session/handshake expired; " +
                    "restart the match";
                Close();
                return;
            }
            byte[] output = new byte[1069];
            for (
                int count = 0;
                count < 128 && wire.Available > 0;
                count++)
            {
                IPEndPoint from =
                    new IPEndPoint(
                        IPAddress.Any,
                        0);

                byte[] packet =
                    wire.Receive(ref from);

                if (
                    !from.Equals(Server) ||
                    packet.Length > 1069)
                {
                    continue;
                }

                int action;

                int size = Native.sg_input(
                    ctx,
                    packet,
                    packet.Length,
                    output,
                    output.Length,
                    out action);

                if (size < 0)
                {
                    Status =
                        "Rejected invalid/auth/replay packet";

                    continue;
                }

                if (action == 1)
                {
                    wire.Send(
                        output,
                        size,
                        Server);
                }

                if (
                    action == 2 &&
                    received.Count < 256)
                {
                    byte[] plaintext =
                        new byte[size];

                    Buffer.BlockCopy(
                        output,
                        0,
                        plaintext,
                        0,
                        size);

                    received.Enqueue(plaintext);
                }
            }

            if (
                !Ready &&
                age.Elapsed.TotalSeconds >= retryAt)
            {
                retryAt =
                    age.Elapsed.TotalSeconds + 0.5;

                int size = Native.sg_retry(
                    ctx,
                    output,
                    output.Length);

                if (size < 0)
                {
                    throw new InvalidOperationException(
                        "Handshake failed");
                }

                if (size > 0)
                {
                    wire.Send(
                        output,
                        size,
                        Server);
                }
            }

            if (Ready)
            {
                Status =
                    "Secure: X25519 / AES-256-GCM";
            }
        }
        catch (SocketException error)
        {
            if (
                error.SocketErrorCode !=
                SocketError.WouldBlock)
            {
                Status =
                    "UDP error: " +
                    error.SocketErrorCode;

                Close();
            }
        }
        catch (Exception error)
        {
            Status = error.Message;
            Close();
        }
    }

    public int Send(
        byte[] bytes,
        int length,
        IPEndPoint destination)
    {
        if (
            !Ready ||
            !Server.Equals(destination))
        {
            return 0;
        }

        if (
            bytes == null ||
            length != bytes.Length ||
            length == 0 ||
            length > 1024)
        {
            throw new ArgumentException(
                "Invalid inner packet length");
        }

        byte[] encrypted = new byte[1069];

        int size = Native.sg_seal(
            ctx,
            bytes,
            length,
            encrypted,
            encrypted.Length);

        if (size < 0)
        {
            Status =
                "Encryption failed; reconnect required";

            Close();
            return 0;
        }

        return wire.Send(
            encrypted,
            size,
            Server);
    }

    public byte[] Receive(
        ref IPEndPoint from)
    {
        from = Server;
        return received.Dequeue();
    }

    public void Close()
    {
        wire?.Close();
        wire = null;

        if (ctx != IntPtr.Zero)
        {
            Native.sg_destroy(ctx);
            ctx = IntPtr.Zero;
        }

        received.Clear();
    }

    public void Dispose()
    {
        Close();
    }
}