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
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_search_lan();
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_search_favorites();
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_search_summary([Out] byte[] b,int cap);
        [DllImport(D,CallingConvention=CallingConvention.Cdecl)] internal static extern int p7_search_log([Out] byte[] b,int cap);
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
    readonly Action<string> log;
    readonly byte[] diagnosticBuffer=new byte[8192];
    readonly byte[] summaryBuffer=new byte[2048];
    public string SearchDiagnostics {get;private set;}="Steam search has not started.";
    public Pr7SteamService(string project,string build,Action<string> logger=null,bool strategy=false)
    {
        log=logger;
        int profile = strategy ? 2 : 0;
        if(N.p7_init(profile,project,build,"")!=1) throw new InvalidOperationException(Error);
        try{ReadDiagnostics();}
        catch(EntryPointNotFoundException e){
            N.p7_shutdown();
            throw new InvalidOperationException("Steam diagnostics API missing. Close Unity, copy the rebuilt pr7_steam.dll into Assets/Plugins/x86_64, then reopen Unity.",e);
        }
    }
    public int State {get{return disposed?5:N.p7_state();}}
    public bool Ready {get{return State==4;}}
    public string Error {get{byte[] b=new byte[2048];int n=N.p7_error(b,b.Length);return n<0?"Native error":Encoding.UTF8.GetString(b,0,n);}}
    void ReadDiagnostics()
    {
        int n;
        // Keep frame time bounded when App ID 480 returns many unrelated entries.
        for(int i=0;i<256;i++){
            n=N.p7_search_log(diagnosticBuffer,diagnosticBuffer.Length);
            if(n<0)throw new InvalidOperationException("Steam search log buffer is too small.");
            if(n==0)break;
            log?.Invoke(Encoding.UTF8.GetString(diagnosticBuffer,0,n));
        }
        n=N.p7_search_summary(summaryBuffer,summaryBuffer.Length);
        if(n<0)throw new InvalidOperationException("Steam search summary buffer is too small.");
        SearchDiagnostics=Encoding.UTF8.GetString(summaryBuffer,0,n);
    }
    public void Pump(){if(!disposed){N.p7_pump();ReadDiagnostics();}}
    enum SearchKind { Internet, Lan, Favorites }
    public void Search(){StartSearch(SearchKind.Internet);}
    public void SearchLan(){StartSearch(SearchKind.Lan);}
    public void SearchFavorites(){StartSearch(SearchKind.Favorites);}
    void StartSearch(SearchKind kind){
        int result;
        try{
            switch(kind){
            case SearchKind.Lan:result=N.p7_search_lan();break;
            case SearchKind.Favorites:result=N.p7_search_favorites();break;
            default:result=N.p7_search();break;
            }
        }
        catch(EntryPointNotFoundException e){
            throw new InvalidOperationException("Steam search API missing ("+kind+"). Close Unity, copy the rebuilt pr7_steam.dll into Assets/Plugins/x86_64, then reopen Unity.",e);
        }
        ReadDiagnostics();
        if(result!=1)throw new InvalidOperationException(Error);
    }
    public int Count {get{return N.p7_count();}}
    public string Row(int i){byte[] b=new byte[2048];int n=N.p7_row(i,b,b.Length);if(n<0)throw new InvalidOperationException(Error);return Encoding.UTF8.GetString(b,0,n);}
    public void Join(int i){if(N.p7_join(i)!=1)throw new InvalidOperationException(Error);}
    public void Leave(){if(!disposed){N.p7_leave();ReadDiagnostics();}}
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
