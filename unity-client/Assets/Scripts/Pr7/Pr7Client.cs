using System;
using System.Collections.Generic;
using System.Net;
using System.Text;
using UnityEngine;

public sealed class Pr7Client:MonoBehaviour
{
    public bool steamProfile=true;
    public string projectTag="team07",buildId="pr7-v1";
    public string host="127.0.0.1",serverPin="";
    public int port=54000;
    public bool prediction=true;
    Pr7SteamService steam;
    SecureUdpClient udp;
    readonly List<TurnInput> pending=new List<TurnInput>();
    PredictionWorld basis=new PredictionWorld(),view=new PredictionWorld();
    int player=-1;
    uint nextId,processed,revision;
    double retryAt,beatAt,joinDeadline,lastSnapshot;
    bool joining,inGame;
    string status="Idle";
    double Now {get{return Time.realtimeSinceStartupAsDouble;}}
    bool Ready {get{return steamProfile?steam!=null&&steam.Ready:udp!=null&&udp.Ready;}}
    void Awake(){Application.runInBackground=true;}
    void Start()
    {
        if(steamProfile)try{steam=new Pr7SteamService(projectTag,buildId,line=>Debug.Log(line));}catch(Exception e){status="Error: "+e.Message;Debug.LogException(e);}
    }
    void ResetGame()
    {
        pending.Clear();basis=new PredictionWorld();view=basis.Copy();player=-1;
        nextId=processed=revision=0;joining=inGame=false;retryAt=beatAt=0;
    }
    bool Send(byte[] b)
    {
        if(!Ready)return false;
        return steamProfile?steam.Send(b):udp.Send(b,b.Length,udp.Server)>0;
    }
    void Leave(string message="Idle")
    {
        try{if(Ready)Send(Encoding.ASCII.GetBytes("LEAVE"));}catch(Exception){}
        steam?.Leave();udp?.Close();udp=null;ResetGame();status=message;
    }
    void BeginJoin(int index=-1)
    {
        ResetGame();joining=true;joinDeadline=Now+25;status="Joining";
        if(steamProfile)steam.Join(index);
        else udp=new SecureUdpClient(host,port,serverPin);
    }
    byte[] Receive()
    {
        if(steamProfile)return steam.Receive();
        if(udp.Available==0)return null;
        IPEndPoint from=null;return udp.Receive(ref from);
    }
    void Rebuild()
    {
        view=basis.Copy();if(!prediction || player<0)return;
        foreach(var input in pending)PredictionRules.Apply(view,player,input,false);
    }
    void Snapshot(WorldSnapshot s)
    {
        if(s.Player<0 || s.Player>1 || s.Revision<=revision ||
           (player>=0 && s.Player!=player) || s.ProcessedInput<processed || s.ProcessedInput>nextId)return;
        player=s.Player;revision=s.Revision;processed=s.ProcessedInput;
        basis=s.World.Copy();pending.RemoveAll(x=>x.Id<=processed);Rebuild();
        lastSnapshot=Now;joining=false;
        if(!inGame && steamProfile)Debug.Log(steam.Details());
        inGame=true;status="InGame; result="+s.Result;
    }
    void Update()
    {
        try
        {
            steam?.Pump();udp?.Pump();
            if(steamProfile && steam!=null && steam.State==5) {
                string error=steam.Error;Leave("Error: "+error);return;
            }
            if(!joining && !inGame)return;
            if(joining && Now>joinDeadline){Leave("Error: join/game snapshot timeout");return;}
            if(inGame && (!Ready || Now-lastSnapshot>6)){Leave("Error: connection lost; search again");return;}
            if(!Ready)return;
            for(int i=0;i<128;i++) {
                byte[] b=Receive();if(b==null)break;
                WorldSnapshot s;if(PredictionCodec.TryDecodeSnapshot(b,out s))Snapshot(s);
            }
            if(Now>=retryAt) {
                retryAt=Now+0.2;
                if(player<0)Send(PredictionCodec.Hello());
                else foreach(var input in pending)Send(PredictionCodec.EncodeInput(input));
            }
            if(player>=0 && Now>=beatAt){beatAt=Now+1;Send(Encoding.ASCII.GetBytes("BEAT"));}
        }
        catch(Exception e){Leave("Error: "+e.Message);}
    }
    void Submit(TurnAction action,int dx,int dy)
    {
        if(!inGame || !Ready || pending.Count>=32 || nextId==uint.MaxValue || Now-lastSnapshot>5)return;
        var input=new TurnInput{Id=++nextId,Turn=view.Turn,Action=action,Dx=dx,Dy=dy,SentAt=Now};
        pending.Add(input);Rebuild();Send(PredictionCodec.EncodeInput(input));
    }
    void Click(Action action){try{action();}catch(Exception e){Leave("Error: "+e.Message);}}
    void OnGUI()
    {
        GUILayout.BeginArea(new Rect(10,10,700,850));
        GUILayout.Label((steamProfile?"Steam Sockets":"IP / AES-GCM")+"; "+status);
        if(!joining && !inGame) {
            if(steamProfile && steam!=null) {
                int state=steam.State;
                GUILayout.Label(state==1?"Searching":state==2?"ResultsReady":"Idle");
                GUI.enabled=state!=1 && state!=3;
                if(GUILayout.Button("Find favorite sessions"))Click(()=>steam.SearchFavorites());
                if(GUILayout.Button("Find LAN sessions"))Click(()=>steam.SearchLan());
                if(GUILayout.Button("Find Internet sessions"))Click(()=>steam.Search());
                GUI.enabled=true;
                if(state==2) {
                    if(steam.Count==0)GUILayout.Label("No compatible sessions found");
                    for(int i=0;i<steam.Count;i++) {
                        int selected=i;string[] row=steam.Row(i).Split('|');
                        GUILayout.Label("Name: "+row[1]+"; map: "+row[2]+"; players: "+row[3]+"/"+row[4]+"; SteamID: "+row[0]);
                        if(GUILayout.Button("Join "+row[1]))Click(()=>BeginJoin(selected));
                    }
                }
                GUILayout.Label(steam.SearchDiagnostics);
            } else if(!steamProfile && GUILayout.Button("Connect diagnostic IP"))Click(()=>BeginJoin());
        }
        if(joining || inGame || (steam!=null && steam.State==1))
            if(GUILayout.Button("Leave / cancel"))Leave();
        if(inGame) {
            GUILayout.Label("Player="+player+" turn="+view.Turn+" active="+view.ActivePlayer);
            for(int i=0;i<2;i++){var u=view.Units[i];GUILayout.Label("Unit "+i+": ("+u.X+","+u.Y+") AP="+u.Ap);}
            if(pending.Count==0)prediction=GUILayout.Toggle(prediction,"Prediction");
            if(GUILayout.Button("Step right"))Submit(TurnAction.Step,1,0);
            if(GUILayout.Button("Step left"))Submit(TurnAction.Step,-1,0);
            if(GUILayout.Button("Step up"))Submit(TurnAction.Step,0,1);
            if(GUILayout.Button("Step down"))Submit(TurnAction.Step,0,-1);
            if(GUILayout.Button("March right"))Submit(TurnAction.March,1,0);
            if(GUILayout.Button("End turn"))Submit(TurnAction.EndTurn,0,0);
        }
        GUILayout.EndArea();
    }
    void OnDestroy(){Leave();steam?.Dispose();steam=null;}
}
