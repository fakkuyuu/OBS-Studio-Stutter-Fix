using System;
using System.IO;
using System.Text;
using System.Linq;
using System.Drawing;
using System.Threading;
using System.Diagnostics;
using System.Globalization;
using System.Collections.Generic;
using System.Windows.Forms;

[assembly: System.Reflection.AssemblyTitle("FrameCheck")]
[assembly: System.Reflection.AssemblyVersion("2.1.0.0")]
[assembly: System.Reflection.AssemblyDescription("Local repeated-frame analysis for recordings")]

public static class Lang {
 public static bool Japanese=CultureInfo.CurrentUICulture.TwoLetterISOLanguageName=="ja";
 public static string T(string ja,string en){return Japanese?ja:en;}
}

public class RunItem {
 public int start,end;
 public double time,ms,before,during,after;
 public bool priority,exact;
 public int similar=-1;
 static string Number(double d){return d<0?"":d.ToString("0.000",CultureInfo.InvariantCulture);}
 public string[] Fields() {
  return new[]{priority?(exact?Lang.T("動作中・一致","Exact in motion"):Lang.T("動作中・近似","Near in motion")):Lang.T("一致","Exact"),Scan.Stamp(time),
   start.ToString(),end.ToString(),(end-start+1).ToString(),ms.ToString("0.0",CultureInfo.InvariantCulture),
   Number(before),Number(during),Number(after),similar<0?"":"#"+similar};
 }
}
public class Scan {
 public int frames,exactCount;
 public List<RunItem> hits=new List<RunItem>();
 public double tb,first,last,step;
 string prev;
 internal List<double> motion=new List<double>(),times=new List<double>();
 internal List<bool> equal=new List<bool>();
 public static string Stamp(double t) {var ts=TimeSpan.FromMilliseconds(Math.Round(1000*t));return ((long)ts.TotalMinutes).ToString("00")+":"+ts.Seconds.ToString("00")+"."+ts.Milliseconds.ToString("000");}
 public void Add(string line){
  if(line.StartsWith("#tb 0:")){string[] q=line.Substring(6).Trim().Split('/');tb=double.Parse(q[0],CultureInfo.InvariantCulture)/double.Parse(q[1],CultureInfo.InvariantCulture);return;}
  if(line.StartsWith("#")||line.Length==0)return;
  string[] a=line.Split(',');if(a.Length<6||tb<=0)throw new InvalidDataException(Lang.T("時刻を取得できません。","Cannot read frame timestamps."));
  double t=long.Parse(a[2],CultureInfo.InvariantCulture)*tb;if(frames==0)first=t;t-=first;
  string hash=a[4].Trim()+":"+a[5].Trim();
  if(frames>0 && t<last-0.00001)throw new InvalidDataException(Lang.T("時刻が逆行しています。","Frame timestamps went backwards."));
  if(frames>0&&t>last)step=t-last;
  equal.Add(hash==prev);times.Add(t);if(hash==prev)exactCount++;
  prev=hash;frames++;last=t;
 }
 // One grey frame per demuxed video frame, in presentation order. The other
 // pipe carries the hash and PTS. Drain them independently to avoid blocking.
 void Motion(Stream input) {
  const int pixels=352*186;
  byte[] previous=new byte[pixels],current=new byte[pixels];
  for(;;){
   int filled=0;
   while(filled<pixels){
    int n=input.Read(current,filled,pixels-filled);
    if(n==0){if(filled==0)return;throw new InvalidDataException(Lang.T("画素データが途中で切れました。","Incomplete comparison frame."));}
    filled+=n;
   }
   int sum=0;
   if(motion.Count>0)for(int i=0;i<pixels;i++){
    int d=current[i]-previous[i];sum+=d<0?-d:d;
   }
   motion.Add(sum/(double)pixels);
   byte[] tmp=current;current=previous;previous=tmp;
  }
 }
 double At(int i){return i>=1&&i<frames?motion[i]:-1;}
 bool Moving(int i,int dir,double lower,bool exact){
  if(At(i)<lower)return false;
  for(int k=1;k<=(exact?5:2);k++)if(At(i+dir*k)>=lower)return true;
  return false;
 }
 // Compare motion patterns, not identity. Keep recurring events visible.
 // A bounded search also keeps long 30 fps animations inexpensive.
 void FindSimilar(){
  var recent=new Dictionary<int,Queue<RunItem>>();
  foreach(var r in hits){
   if(!r.priority || r.start<13 || r.end+12>=frames)continue;
   int len=r.end-r.start;
   double sum=0;
   for(int k=-12;k<=len+12;k++)sum+=motion[r.start+k];
   int bucket=(int)Math.Floor(Math.Log(sum)/Math.Log(1.1));
   for(int q=bucket-1;q<=bucket+1;q++){
    Queue<RunItem> items;
    if(!recent.TryGetValue(q,out items))continue;
    foreach(var prevItem in items){
     if(prevItem.end-prevItem.start!=len || r.start-prevItem.end<=120)continue;
     double err=0,other=0;
     for(int k=-12;k<=len+12 && err<=0.05*sum;k++){
      double y=motion[prevItem.start+k];other+=y;err+=Math.Abs(motion[r.start+k]-y);
     }
     if(err>0.05*Math.Min(sum,other))continue;
     if(r.similar<0)r.similar=prevItem.start;
     if(prevItem.similar<0)prevItem.similar=r.start;
    }
   }
   Queue<RunItem> list;
   if(!recent.TryGetValue(bucket,out list))recent.Add(bucket,list=new Queue<RunItem>());
   if(list.Count>=32)list.Dequeue();
   list.Enqueue(r);
  }
 }
 public void Finish(){
  if(frames==0)throw new InvalidDataException(Lang.T("映像を読み取れませんでした。","No video frames could be read."));
  if(motion.Count!=frames)throw new InvalidDataException(Lang.T("比較画像と映像のコマ数が一致しません。","The two frame counts differ. No results were saved."));
  hits.Clear();
  for(int i=1;i<frames;){
   bool exact=equal[i];
   if(!exact && motion[i]>0.35){i++;continue;}
   int start=i;
   double max=motion[i++];
   while(i<frames && equal[i]==exact && (exact||motion[i]<=0.35)){
    max=Math.Max(max,motion[i]);i++;
   }
   double lower=Math.Max(2.0,max*8);
   bool strong=i-start<=12 && Moving(start-1,-1,lower,exact) && Moving(i,1,lower,exact);
   if(!exact&&!strong)continue;
   hits.Add(new RunItem{start=start,end=i-1,exact=exact,priority=strong,time=times[start],
    ms=1000*((i<frames?times[i]:last+step)-times[start]),before=At(start-1),during=max,after=At(i)});
  }
  FindSimilar();
 }
 public string Summary(){return string.Format(Lang.T("{0:N0} 枚　完全一致 {1:N0} 枚（{2} 区間）　近似 {3} 区間　動作中の候補 {4} 区間（類似パターンあり {5}）","Frames {0:N0}    |    Exact repeats {1:N0} / groups {2}    |    Near {3}    |    In motion {4}    |    Recurring {5}"),frames,exactCount,hits.Count(r=>r.exact),hits.Count(r=>!r.exact),hits.Count(r=>r.priority),hits.Count(r=>r.similar>=0));}
 public string ShareText(bool crop){
  var output=new StringBuilder();
  output.AppendLine("FrameCheck 2.1 | "+(crop?Lang.T("完全一致は中央","Exact in center"):Lang.T("完全一致は全画面","Exact on full frame")));
  output.AppendLine(Summary());
  var rows=hits.Where(r=>r.priority).OrderBy(r=>r.similar>=0).ThenByDescending(r=>r.end-r.start).ThenBy(r=>r.start).Take(5);
  foreach(var r in rows){
   output.AppendLine(Stamp(r.time)+"  #"+r.start+(r.end>r.start?"-"+r.end:"")+"  "+r.Fields()[0]+"  "+r.ms.ToString("0.0",CultureInfo.InvariantCulture)+" ms"+
    (r.similar>=0?Lang.T("  類似あり","  recurring"):""));
  }
  output.Append(Lang.T("動作中の候補を最大5件表示。原因は未判定です。","Up to 5 in-motion candidates. Cause unknown."));
  return output.ToString();
 }
 public static string Head {get{return Lang.T("判定,先頭時刻,開始番号,終了番号,重複枚数,余分な保持ms,直前差,区間最大差,直後差,類似の動き","Match,Time,First,Last,Repeats,Extra ms,Before,Peak diff,After,Similar at");}}
 public void Save(string path){
  using(var w=new StreamWriter(path,false,new UTF8Encoding(true))){
   w.WriteLine(Head);foreach(var r in hits)w.WriteLine(string.Join(",",r.Fields()));
  }
 }
 public static string SelectedFF;
 public static string FF(){
  if(!string.IsNullOrEmpty(SelectedFF)&&File.Exists(SelectedFF))return SelectedFF;
  foreach(var item in new[]{AppDomain.CurrentDomain.BaseDirectory}.Concat((Environment.GetEnvironmentVariable("PATH")??"").Split(';'))){
   try{
    string dir=Environment.ExpandEnvironmentVariables(item.Trim().Trim('"'));
    if(dir.Length<3||dir[1]!=':'||(dir[2]!='\\'&&dir[2]!='/'))continue;
    string p=Path.Combine(dir,"ffmpeg.exe");
    if(File.Exists(p))return p;
   }catch(ArgumentException){}catch(NotSupportedException){}
  }
  return null;
 }
 public static Scan Read(string file,bool crop,Action<Scan> report,Func<bool> cancel){
  if(!File.Exists(file))throw new FileNotFoundException(Lang.T("録画ファイルがありません。","Recording not found."));
  FileInfo info=new FileInfo(file);long size=info.Length;var modified=info.LastWriteTimeUtc;
  Scan s=new Scan();
  const string roi="crop=trunc(iw*11/30)*2:trunc(ih*31/90)*2:trunc(iw/15)*2:trunc(ih/9)*2";
  string filter=crop?" -vf "+roi:"";
  string args="-hide_banner -v quiet -xerror -nostdin -threads 3 -filter_threads 1 -protocol_whitelist file,pipe -i \""+file+"\" -map 0:v:0 -an -sn -dn"+filter+
   " -fps_mode passthrough -enc_time_base demux -threads:v 1 -f framehash -hash murmur3 -"+
   " -map 0:v:0 -vf "+roi+",scale=352:186:flags=area,format=gray -fps_mode passthrough -threads:v 1 -f rawvideo pipe:2";
  string ff=FF();
  if(ff==null)throw new FileNotFoundException(Lang.T("ffmpeg.exe を指定してください。","Choose ffmpeg.exe first."));
  var si=new ProcessStartInfo(ff,args);
  si.UseShellExecute=false;si.CreateNoWindow=true;si.RedirectStandardOutput=true;si.RedirectStandardError=true;
  using(var p=Process.Start(si)){
   Exception failure=null;
   Thread reader=new Thread(()=>{
    try{s.Motion(p.StandardError.BaseStream);}catch(Exception ex){failure=ex;try{p.Kill();}catch{}}
   });
   reader.IsBackground=true;reader.Start();
   try{
    try{p.PriorityClass=ProcessPriorityClass.BelowNormal;}catch{}
    string line;var watch=Stopwatch.StartNew();
    while((line=p.StandardOutput.ReadLine())!=null){
     if(cancel())throw new OperationCanceledException();
     s.Add(line);if(watch.ElapsedMilliseconds>500){report(s);watch.Restart();}
    }
    p.WaitForExit();reader.Join();if(cancel())throw new OperationCanceledException();
    if(failure!=null)throw failure;
    if(p.ExitCode!=0)throw new InvalidDataException(Lang.T("FFmpegが停止しました。録画の破損やFFmpegのバージョンを確認してください。終了コード ","FFmpeg stopped. Check the file and FFmpeg version. Exit code ")+p.ExitCode);
    info.Refresh();if(info.Length!=size||info.LastWriteTimeUtc!=modified)throw new IOException(Lang.T("解析中にファイルが変更されました。録画終了後に再実行してください。","The file changed during analysis. Try again after recording stops."));
    s.Finish();return s;
   }finally{if(!p.HasExited)try{p.Kill();}catch{}reader.Join();}
  }
 }
}

public class FrameCheck : Form {
 readonly Button copy=new Button(), choose=new Button(), stop=new Button(), save=new Button(), tools=new Button();
 readonly CheckBox crop=new CheckBox(), focus=new CheckBox();
 readonly Label status=new Label(), fileLabel=new Label(), help=new Label();
 readonly ComboBox lang=new ComboBox();
 readonly ListView list=new ListView();
 Scan data;
 string file;
 volatile bool quit;
 bool busy,closeAfter,isCrop;
 static string T(string ja,string en){return Lang.T(ja,en);}
 [STAThread]public static int Main(string[] args){
  Application.EnableVisualStyles();Application.SetCompatibleTextRenderingDefault(false);
  Application.Run(new FrameCheck(args));return 0;
 }
 public FrameCheck(string[] args){
  Text="FrameCheck 2.1";
  Font=new Font("Segoe UI",10);AutoScaleMode=AutoScaleMode.Dpi;
  AutoScaleDimensions=new SizeF(96,96);
  ClientSize=new Size(1070,565);MinimumSize=new Size(910,440);
  StartPosition=FormStartPosition.CenterScreen;AllowDrop=true;
  BackColor=Color.FromArgb(245,248,251);ForeColor=Color.FromArgb(26,46,66);
  var top=new Panel{Dock=DockStyle.Top,Height=148};
  var bottom=new Panel{Dock=DockStyle.Bottom,Height=70};
  list.Dock=DockStyle.Fill;list.View=View.Details;list.FullRowSelect=true;
  list.GridLines=true;list.MultiSelect=false;list.HideSelection=false;
  list.BorderStyle=BorderStyle.FixedSingle;list.ShowItemToolTips=true;
  foreach(int width in new int[]{155,118,83,83,83,112,85,98,79,109})list.Columns.Add("",width);
  Controls.Add(list);Controls.Add(bottom);Controls.Add(top);
  fileLabel.SetBounds(18,13,900,34);fileLabel.AutoEllipsis=true;fileLabel.UseMnemonic=false;
  fileLabel.Font=new Font(Font.FontFamily,13,FontStyle.Bold);
  fileLabel.Anchor=AnchorStyles.Left|AnchorStyles.Top|AnchorStyles.Right;
  lang.DropDownStyle=ComboBoxStyle.DropDownList;lang.Items.AddRange(new object[]{"English","日本語"});
  lang.SetBounds(936,12,116,28);lang.Anchor=AnchorStyles.Top|AnchorStyles.Right;
  lang.SelectedIndex=Lang.Japanese?1:0;
  choose.SetBounds(16,53,126,37);choose.FlatStyle=FlatStyle.Flat;choose.BackColor=Color.FromArgb(18,89,151);choose.ForeColor=Color.White;
  stop.SetBounds(150,53,78,37);stop.Enabled=false;
  crop.SetBounds(245,53,190,37);focus.SetBounds(438,53,217,37);focus.Checked=true;
  tools.SetBounds(800,53,137,37);tools.Anchor=AnchorStyles.Top|AnchorStyles.Right;
  save.SetBounds(944,53,108,37);save.Anchor=AnchorStyles.Top|AnchorStyles.Right;save.Enabled=false;
  copy.SetBounds(915,100,137,36);copy.Anchor=AnchorStyles.Top|AnchorStyles.Right;copy.Enabled=false;
  status.SetBounds(18,106,884,42);status.Anchor=AnchorStyles.Top|AnchorStyles.Left|AnchorStyles.Right;
  top.Controls.AddRange(new Control[]{fileLabel,lang,choose,stop,crop,focus,tools,save,status,copy});
  help.Dock=DockStyle.Fill;help.Padding=new Padding(16,10,10,5);bottom.Controls.Add(help);
  lang.SelectedIndexChanged+=(o,e)=>{Lang.Japanese=lang.SelectedIndex==1;Translate();};
  DragEnter+=(o,e)=>{if(!busy&&e.Data.GetDataPresent(DataFormats.FileDrop))e.Effect=DragDropEffects.Copy;};
  DragDrop+=(o,e)=>{var a=(string[])e.Data.GetData(DataFormats.FileDrop);if(a.Length==1)Start(a[0]);else OneFile();};
  choose.Click+=(o,e)=>{
   using(var d=new OpenFileDialog()){
    d.Filter=T("録画ファイル","Recordings")+"|*.mp4;*.mkv;*.mov;*.flv;*.ts;*.avi;*.m4v;*.webm|"+T("全ファイル","All files")+"|*.*";
    if(d.ShowDialog(this)==DialogResult.OK)Start(d.FileName);
   }
  };
  stop.Click+=(o,e)=>CancelScan();
  FormClosing+=(o,e)=>{if(busy){e.Cancel=true;closeAfter=true;CancelScan();}};
  tools.Click+=(o,e)=>{if(SelectFF()&&data==null)Translate();};
  focus.CheckedChanged+=(o,e)=>Render();
  save.Click+=(o,e)=>Export();
  copy.Click+=(o,e)=>{
   if(data==null)return;
   try{Clipboard.SetText(data.ShareText(isCrop));copy.Text=T("コピー済み","Copied");}
   catch(System.Runtime.InteropServices.ExternalException){MessageBox.Show(this,T("コピーできませんでした。もう一度お試しください。","Clipboard busy. Please try again."),Text);}
  };
  list.DoubleClick+=(o,e)=>Play();
  Shown+=(o,e)=>{if(args.Length==1)Start(args[0]);else if(args.Length>1)OneFile();};
  Translate();
 }
 void OneFile(){MessageBox.Show(this,T("動画は1本ずつ選んでください。","Please select one video at a time."),Text);}
 void FileTitle(){
  fileLabel.Text=file==null?T("録画した動画をここにドロップ","Drop a recording here"):
   Path.GetFileName(file)+(isCrop?T("   [一致・近似とも中央]","   [Center for both checks]"):
   T("   [一致は全画面 / 近似は中央]","   [Full-frame exact / center near]"));
 }
 void Translate(){
  FileTitle();
  choose.Text=T("動画を選ぶ","Open video");stop.Text=T("中止","Stop");
  crop.Text=T("完全一致も中央だけ","Exact in center only");
  focus.Text=T("動作中の候補だけ表示","In-motion matches only");
  copy.Text=T("集計をコピー","Copy summary");save.Text=T("CSV保存","Export CSV");tools.Text=T("FFmpegを選ぶ","Find FFmpeg");
  status.Text=data!=null?data.Summary():Scan.FF()==null?
   T("FFmpeg が必要です。「FFmpegを選ぶ」から ffmpeg.exe を指定してください。","FFmpeg required. Click Find FFmpeg and select ffmpeg.exe. See README for setup."):
   T("解析の準備ができました。近似フレームは常に画面中央で調べます。","Ready. Near matches always use the center to reduce interference from overlays.");
  help.Text=T("青は動作中の停止候補、薄い黄は前後に似た動きが別の場所でもある候補です。ゲーム内の演出も含みます。\nダブルクリックでVLCを3秒前から再生。フレーム番号は0始まり。CSVには全件保存します。",
   "Blue marks brief holds during motion. Yellow marks similar motion elsewhere. Both can occur in normal gameplay.\nDouble-click for VLC playback from 3 seconds earlier. Frame numbers start at 0. CSV includes all matches.");
  int j=0;foreach(string name in Scan.Head.Split(','))list.Columns[j++].Text=name;
  Render();
 }
 bool SelectFF(){
  using(var d=new OpenFileDialog()){
   d.Title=T("信頼できる ffmpeg.exe を選択","Choose your trusted copy of ffmpeg.exe");
   d.Filter="FFmpeg|ffmpeg.exe";
   if(d.ShowDialog(this)!=DialogResult.OK)return false;
   if(!string.Equals(Path.GetFileName(d.FileName),"ffmpeg.exe",StringComparison.OrdinalIgnoreCase)){
    MessageBox.Show(this,T("ffmpeg.exe を選んでください。","Select ffmpeg.exe."),Text);return false;
   }
   Scan.SelectedFF=d.FileName;
   return true;
  }
 }
 void CancelScan(){quit=true;stop.Enabled=false;status.Text=T("中止しています…","Stopping…");}
 void Export(){
  if(data==null)return;
  using(var d=new SaveFileDialog{Filter="CSV|*.csv",DefaultExt="csv",
    FileName=Path.GetFileNameWithoutExtension(file)+(isCrop?"-center":"-full")+"-FrameCheck.csv"}){
   if(d.ShowDialog(this)!=DialogResult.OK)return;
   try{
    if(!d.FileName.EndsWith(".csv",StringComparison.OrdinalIgnoreCase)||string.Equals(d.FileName,file,StringComparison.OrdinalIgnoreCase))
     throw new IOException(T("別名のCSVを指定してください。","Choose a separate CSV file."));
    data.Save(d.FileName);
   }catch(Exception ex){MessageBox.Show(this,ex.Message,Text);}
  }
 }
 void Play(){
  if(list.SelectedItems.Count!=1)return;
  var hit=(RunItem)list.SelectedItems[0].Tag;
  try{
   string vlc=new[]{Environment.SpecialFolder.ProgramFiles,Environment.SpecialFolder.ProgramFilesX86}
    .Select(f=>Environment.GetFolderPath(f)).Where(d=>!string.IsNullOrEmpty(d))
    .Select(d=>Path.Combine(d,"VideoLAN","VLC","vlc.exe")).FirstOrDefault(p=>File.Exists(p));
   if(vlc==null)throw new FileNotFoundException(T("標準の場所にVLCが見つかりません。動画でこの時刻を確認してください。 ",
    "VLC was not found in Program Files. Check this time in your player. ")+Scan.Stamp(hit.time));
   Process.Start(new ProcessStartInfo(vlc,"--no-one-instance --start-time="+Math.Max(0,hit.time-3).ToString("0.000",CultureInfo.InvariantCulture)+" \""+file+"\""){UseShellExecute=false});
  }catch(Exception ex){MessageBox.Show(this,ex.Message,Text);}
 }
 void Render(){
  list.BeginUpdate();list.Items.Clear();
  if(data!=null)foreach(var r in data.hits){
   if(focus.Checked&&!r.priority)continue;
   var it=new ListViewItem(r.Fields()){Tag=r};
   if(r.priority)it.BackColor=r.similar>=0?Color.FromArgb(255,244,209):Color.FromArgb(202,233,255);
   list.Items.Add(it);
  }
  list.EndUpdate();
 }
 void Start(string input){
  if(busy)return;
  if(!File.Exists(input)){MessageBox.Show(this,T("録画ファイルを選択してください。","Choose an existing video file."),Text);return;}
  if(Scan.FF()==null&&!SelectFF())return;
  file=Path.GetFullPath(input);isCrop=crop.Checked;busy=true;quit=false;
  stop.Enabled=true;choose.Enabled=crop.Enabled=save.Enabled=copy.Enabled=lang.Enabled=tools.Enabled=false;
  copy.Text=T("集計をコピー","Copy summary");data=null;FileTitle();Render();status.Text=T("解析中…","Scanning…");
  ThreadPool.QueueUserWorkItem(o=>{
   Scan result=null;string msg;string error=null;
   try{
    result=Scan.Read(file,isCrop,s=>{
     string text=String.Format(T("解析中　{0} まで　{1:N0} 枚　完全一致 {2:N0} 枚","Scanning    {0}    |    {1:N0} frames    |    {2:N0} exact repeats"),Scan.Stamp(s.last),s.frames,s.exactCount);
     BeginInvoke((Action)(()=>{if(!quit)status.Text=text;}));
    },()=>quit);
    msg=result.Summary();
   }catch(OperationCanceledException){msg=T("中止しました。","Scan stopped.");}
   catch(Exception ex){msg=T("解析できませんでした。","Scan failed.");error=ex.Message;}
   BeginInvoke((Action)(()=>{
    busy=false;data=result;status.Text=msg;stop.Enabled=false;
    choose.Enabled=crop.Enabled=lang.Enabled=tools.Enabled=true;save.Enabled=copy.Enabled=data!=null;Render();
    if(closeAfter)Close();else if(error!=null&&!quit)MessageBox.Show(this,error,Text);
   }));
  });
 }
}
