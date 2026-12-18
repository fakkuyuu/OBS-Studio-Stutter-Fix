using System;
using System.Linq;
using System.IO;
using System.Reflection;
using System.Collections.Generic;
using System.Threading;
using System.Windows.Forms;
using System.Text;
using System.Globalization;
class Check {
 const BindingFlags flags=BindingFlags.NonPublic|BindingFlags.Instance;
 static T Get<T>(object o,string n){return (T)o.GetType().GetField(n,flags).GetValue(o);}
 static void Require(bool ok,string message){if(!ok)throw new Exception(message);}
 static Scan Run(string path,bool crop){return Scan.Read(path,crop,s=>{},()=>false);}
 static string Join(Scan s){return string.Join(" ",s.hits.Select(h=>h.start+"-"+h.end));}
 [STAThread]static void Main(string[] a){
  try{
   Console.OutputEncoding=Encoding.UTF8;
   string path=a[0],test=a[1],demo=path+"/demo/two-holds.mkv",control=path+"/demo/smooth.mkv";
   
   Environment.SetEnvironmentVariable("PATH","");
   Require(Path.GetFullPath(Scan.FF())==Path.GetFullPath(Path.Combine(path,"ffmpeg.exe")),"Bundled FFmpeg missing");
   Console.WriteLine("PATH empty, loading "+Scan.FF());
   Application.EnableVisualStyles();
   Application.SetCompatibleTextRenderingDefault(false);
   Lang.Japanese=false;
   using(var form=new FrameCheck(new string[0])){
    var handle=form.Handle;
    var list=Get<ListView>(form,"list");
    foreach(string f in new[]{demo,control}){
     form.GetType().GetMethod("Start",flags).Invoke(form,new object[]{f});
     var start=DateTime.UtcNow;
     while(Get<bool>(form,"busy")){
      Application.DoEvents();Thread.Sleep(5);
      if((DateTime.UtcNow-start).TotalSeconds>45)throw new Exception("UI timeout");
     }
     var s=Get<Scan>(form,"data");
     Require(s!=null&&s.frames==240&&list.Items.Count==(f==demo?2:0),"bad GUI results");
     var locale=Get<ComboBox>(form,"lang");
     foreach(int i in new[]{0,1,0}){
      locale.SelectedIndex=i;
      Require(list.Columns[0].Text==(i==0?"Match":"判定"),"translation");
      Console.WriteLine(Get<Label>(form,"status").Text);
      if(f==demo){
       Require(list.Items[0].SubItems[2].Text=="60"&&list.Items[0].SubItems[3].Text=="62"&&list.Items[1].SubItems[2].Text=="150","number mismatch");
       Require(list.Items[1].Text==(i==0?"Near in motion":"動作中・近似"),"locale mismatch");
       var report=s.ShareText(false);Require(report.Contains("#60-62")&&report.Contains("#150")&&!report.Contains("mkv")&&!report.Contains("\\")&&!report.Contains("two-holds"),"share");if(i==0)File.WriteAllText(test+"/summary.txt",report);s.Save(test+"/demo-"+i+".csv");
      }
     }
    }
   }
   Require(Join(Run(demo,true))=="60-62 150-150","center mode");
   Require(Run(control,true).hits.Count==0,"center control");
   Console.WriteLine("PASS");
  }catch(Exception e){Console.WriteLine(e);Environment.ExitCode=1;}
 }
}