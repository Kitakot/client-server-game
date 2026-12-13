using System;
using System.Runtime.InteropServices;
using System.Text;

public sealed class Pr7SteamService : IDisposable
{
    static class N
    {
        const string D="pr7_steam";
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_init(int server,string project,string build,string token);
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern void p7_shutdown();
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern void p7_pump();
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_state();
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_search();
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_count();
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_row(int i,[Out] byte[] b,int cap);
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_join(int i);
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern void p7_leave();
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_send(uint peer,byte[] b,int size);
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_recv(out uint peer,[Out] byte[] b,int cap);
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_error([Out] byte[] b,int cap);
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_details(uint peer,[Out] byte[] b,int cap);
    }
    bool disposed;
    public Pr7SteamService(string project,string build)
    {
        if(N.p7_init(0,project,build,"")!=1) throw new InvalidOperationException(Error);
    }
    public int State {get{return disposed?5:N.p7_state();}}
    public bool Ready {get{return State==4;}}
    public string Error {get{byte[] b=new byte[2048];int n=N.p7_error(b,b.Length);return n<0?"Native error":Encoding.UTF8.GetString(b,0,n);}}
    public void Pump(){if(!disposed)N.p7_pump();}
    public void Search(){if(N.p7_search()!=1)throw new InvalidOperationException(Error);}
    public int Count {get{return N.p7_count();}}
    public string Row(int i){byte[] b=new byte[2048];int n=N.p7_row(i,b,b.Length);if(n<0)throw new InvalidOperationException(Error);return Encoding.UTF8.GetString(b,0,n);}
    public void Join(int i){if(N.p7_join(i)!=1)throw new InvalidOperationException(Error);}
    public void Leave(){if(!disposed)N.p7_leave();}
    public bool Send(byte[] b){return !disposed && N.p7_send(0,b,b.Length)==1;}
    public byte[] Receive()
    {
        byte[] b=new byte[1024];uint peer;int n=N.p7_recv(out peer,b,b.Length);
        if(n<0)throw new InvalidOperationException(Error);
        if(n==0)return null;Array.Resize(ref b,n);return b;
    }
    public string Details()
    {
        byte[] b=new byte[8192];int result=N.p7_details(0,b,b.Length);
        if(result!=0)return "Route details unavailable/truncated";
        int n=Array.IndexOf(b,(byte)0);return Encoding.UTF8.GetString(b,0,n<0?b.Length:n);
    }
    public void Dispose(){if(!disposed){disposed=true;N.p7_shutdown();}}
}
