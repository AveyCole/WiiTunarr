package net.wiitunarr.announcer;

import android.app.*;
import android.os.*;
import android.content.*;
import android.graphics.*;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.media.ExifInterface;
import android.view.*;
import android.widget.*;
import android.text.InputType;
import android.util.Base64;
import org.json.JSONObject;
import java.io.*;
import java.net.*;
import java.util.concurrent.*;

public final class MainActivity extends Activity {
 private EditText address,message;
 private TextView status,imageLabel;
 private ImageView preview;
 private CheckBox attachImage,allChannels;
 private RadioButton bulletinMode,imageMode;
 private Spinner fit,soundMode;
 private SeekBar soundVolume;
 private CheckBox repeatSound;
 private TextView soundLabel;
 private String soundData;
 private String imageData;
 private final ExecutorService workers=Executors.newFixedThreadPool(2);
 private final Handler main=new Handler(Looper.getMainLooper());
 private android.content.SharedPreferences prefs;
 private final int BG=Color.rgb(16,24,39),FG=Color.rgb(239,245,250),MUTED=Color.rgb(162,180,197);
 private LinearLayout content;
 private int dp(int n){return (int)(n*getResources().getDisplayMetrics().density+.5f);}
 @Override public void onCreate(Bundle state){
  super.onCreate(state);prefs=getSharedPreferences("connection",MODE_PRIVATE);
  ScrollView scroll=new ScrollView(this);scroll.setFillViewport(true);scroll.setBackgroundColor(BG);scroll.setFitsSystemWindows(true);
  content=new LinearLayout(this);content.setOrientation(LinearLayout.VERTICAL);content.setPadding(dp(20),dp(22),dp(20),dp(30));scroll.addView(content);setContentView(scroll);
  content.setOnApplyWindowInsetsListener((v,insets)->{v.setPadding(dp(20),dp(18)+insets.getSystemWindowInsetTop(),dp(20),dp(24)+insets.getSystemWindowInsetBottom());return insets;});
  label("WIITUNARR",13,MUTED);label("Mobile announcements",28,FG);
  status=label("Connect to your PC bridge to get started.",15,MUTED);
  TextView settings=label("Connection settings",17,FG);
  address=edit("Bridge address",false);address.setSingleLine(true);address.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_URI);address.setText(prefs.getString("address",""));
  button("Connect / check status",false,()->{saveConnection();status();});
  label("Use home Wi-Fi, or connect both devices to Tailscale when away. Keep the PC bridge running.",13,MUTED);
  RadioGroup modes=new RadioGroup(this);modes.setOrientation(RadioGroup.HORIZONTAL);bulletinMode=new RadioButton(this);bulletinMode.setId(View.generateViewId());bulletinMode.setText("Bulletin");bulletinMode.setTextColor(FG);imageMode=new RadioButton(this);imageMode.setId(View.generateViewId());imageMode.setText("Image only");imageMode.setTextColor(FG);modes.addView(bulletinMode);modes.addView(imageMode);content.addView(modes);bulletinMode.setChecked(true);
  message=edit("Announcement text",true);message.setText("This is a test of the local broadcast system.");message.setMinLines(3);message.setGravity(Gravity.TOP);
  attachImage=new CheckBox(this);attachImage.setText("Include bordered image on the right");attachImage.setTextColor(FG);content.addView(attachImage);
  button("Choose image",false,()->{Intent i=new Intent(Intent.ACTION_OPEN_DOCUMENT);i.setType("image/*");i.addCategory(Intent.CATEGORY_OPENABLE);startActivityForResult(i,7);});
  imageLabel=label("No image selected",13,MUTED);
  fit=new Spinner(this);ArrayAdapter<String> fits=new ArrayAdapter<>(this,android.R.layout.simple_spinner_dropdown_item,new String[]{"Fit","Fill"});fit.setAdapter(fits);content.addView(fit);fit.setVisibility(View.GONE);
  modes.setOnCheckedChangeListener((group,id)->{boolean image=imageMode.isChecked();message.setVisibility(image?View.GONE:View.VISIBLE);attachImage.setVisibility(image?View.GONE:View.VISIBLE);fit.setVisibility(image?View.VISIBLE:View.GONE);});
  allChannels=new CheckBox(this);allChannels.setText("Include Tunarr + Plex Live TV");allChannels.setTextColor(FG);allChannels.setChecked(true);content.addView(allChannels);
  label("Broadcast sound",17,FG);
  soundMode=new Spinner(this);soundMode.setAdapter(new ArrayAdapter<String>(this,android.R.layout.simple_spinner_dropdown_item,new String[]{"Silent","Quiet tone","Custom sound"}));content.addView(soundMode);
  soundLabel=label("Volume: 20% • no custom sound selected",13,MUTED);
  soundVolume=new SeekBar(this);soundVolume.setMax(100);soundVolume.setProgress(20);content.addView(soundVolume);
  soundVolume.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener(){public void onStartTrackingTouch(SeekBar b){}public void onStopTrackingTouch(SeekBar b){}public void onProgressChanged(SeekBar b,int n,boolean u){soundLabel.setText("Volume: "+n+"%"+(soundData==null?" • no custom sound selected":" • custom sound ready"));}});
  repeatSound=new CheckBox(this);repeatSound.setText("Repeat sound until restored");repeatSound.setTextColor(FG);content.addView(repeatSound);
  button("Choose custom sound",false,()->{Intent i=new Intent(Intent.ACTION_OPEN_DOCUMENT);i.setType("audio/*");i.addCategory(Intent.CATEGORY_OPENABLE);startActivityForResult(i,8);});
  label("Optional sound plays with the broadcast. Up to 60 seconds / 8 MB. Program audio stays muted.",13,MUTED);
  button("Preview announcement",false,()->send(false));
  preview=new ImageView(this);preview.setAdjustViewBounds(true);preview.setScaleType(ImageView.ScaleType.FIT_CENTER);LinearLayout.LayoutParams imageParams=new LinearLayout.LayoutParams(-1,dp(220));imageParams.setMargins(0,dp(12),0,dp(12));content.addView(preview,imageParams);preview.setContentDescription("Announcement preview");preview.setVisibility(View.GONE);
  button("Broadcast announcement",true,()->new AlertDialog.Builder(this).setTitle("Interrupt programming?").setMessage("Show this announcement and mute program audio until restored?").setNegativeButton("Cancel",null).setPositiveButton("Broadcast",(dialog,which)->send(true)).show());
  button("Restore programming",false,()->request("/api/announcement/restore",new JSONObject(),false,"Programming restored."));
  label("Preview never goes on air. Direct Plex library playback is unaffected.",13,MUTED);
 }
 private TextView label(String text,int size,int color){TextView v=new TextView(this);v.setText(text);v.setTextSize(size);v.setTextColor(color);v.setPadding(0,dp(6),0,dp(6));content.addView(v);return v;}
 private EditText edit(String hint,boolean multiline){EditText e=new EditText(this);e.setHint(hint);e.setTextColor(FG);e.setHintTextColor(MUTED);e.setTextSize(16);e.setInputType(InputType.TYPE_CLASS_TEXT|(multiline?InputType.TYPE_TEXT_FLAG_MULTI_LINE|InputType.TYPE_TEXT_FLAG_CAP_SENTENCES:0));content.addView(e,new LinearLayout.LayoutParams(-1,-2));return e;}
 private void button(String title,boolean primary,Runnable action){Button b=new Button(this);b.setText(title);b.setAllCaps(false);b.setTextColor(primary?Color.WHITE:FG);GradientDrawable bg=new GradientDrawable();bg.setColor(primary?Color.rgb(176,35,55):Color.rgb(35,52,70));bg.setCornerRadius(dp(12));b.setBackground(bg);LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(-1,dp(52));lp.setMargins(0,dp(8),0,dp(4));content.addView(b,lp);b.setOnClickListener(v->action.run());}
 private void saveConnection(){prefs.edit().putString("address",address.getText().toString().trim()).apply();}
 private void status(){request("/api/announcement/status",null,false,null);}
 private void send(boolean live){
  try {
   JSONObject p=new JSONObject();boolean only=imageMode.isChecked(),include=only||attachImage.isChecked();
   if(include&&imageData==null){show("Choose an image first.");return;}
   String sound=soundMode.getSelectedItemPosition()==1?"tone":soundMode.getSelectedItemPosition()==2?"custom":"silent";
   if(sound.equals("custom")&&soundData==null){show("Choose a custom sound first.");return;}
   JSONObject audio=new JSONObject();audio.put("mode",sound);audio.put("volume",soundVolume.getProgress());audio.put("loop",repeatSound.isChecked());if(sound.equals("custom"))audio.put("data",soundData);p.put("sound",audio);
   p.put("mode",only?"image":"bulletin");p.put("message",message.getText().toString().trim());p.put("scope",allChannels.isChecked()?"all":"bridge");p.put("fit",fit.getSelectedItem().toString());if(include)p.put("image",imageData);
   request(live?"/api/announcement":"/api/announcement/preview",p,!live,live?"Announcement is on air.":null);
  } catch(Exception e){show(e.getMessage());}
 }
 private void request(String path,JSONObject payload,boolean isImage,String success){
  final String host=address.getText().toString().trim().replaceAll("/+$","");
  try{URI uri=new URI(host);if(!("http".equals(uri.getScheme())||"https".equals(uri.getScheme()))||uri.getHost()==null||uri.getUserInfo()!=null||uri.getQuery()!=null||uri.getFragment()!=null)throw new Exception();}catch(Exception e){show("Enter the PC bridge address, for example http://YOUR-PC:8099");return;}
  saveConnection();show("Contacting bridge...");
  workers.execute(()->{HttpURLConnection conn=null;try{
   conn=(HttpURLConnection)new URL(host+path).openConnection();conn.setInstanceFollowRedirects(false);conn.setConnectTimeout(8000);conn.setReadTimeout(15000);conn.setRequestProperty("Accept",isImage?"image/png":"application/json");
   if(payload!=null){byte[] bytes=payload.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8);conn.setRequestMethod("POST");conn.setRequestProperty("Content-Type","application/json");conn.setDoOutput(true);conn.setFixedLengthStreamingMode(bytes.length);try(OutputStream out=conn.getOutputStream()){out.write(bytes);}}
   int code=conn.getResponseCode();InputStream input=code>=400?conn.getErrorStream():conn.getInputStream();byte[] bytes=read(input,10*1024*1024);
   if(code<200||code>=300){String reason="Bridge returned "+code;if(code==404)reason="Update the PC bridge to the Mobile build.";else try{reason=new JSONObject(new String(bytes,java.nio.charset.StandardCharsets.UTF_8)).optString("error",reason);}catch(Exception ignored){}throw new IOException(reason);}
   if(isImage){Bitmap bitmap=BitmapFactory.decodeByteArray(bytes,0,bytes.length);if(bitmap==null)throw new IOException("Invalid preview from bridge.");main.post(()->{preview.setImageBitmap(bitmap);preview.setVisibility(View.VISIBLE);show("Preview only — not broadcasting.");});}
   else {JSONObject state=new JSONObject(new String(bytes,java.nio.charset.StandardCharsets.UTF_8));boolean active=state.optBoolean("active");String result=success!=null?success:(active?"On air: "+state.optString("mode"):"Connected • regular programming");main.post(()->{status.setTextColor(active?Color.rgb(255,135,146):Color.rgb(85,217,193));show(result);});}
  }catch(Exception e){main.post(()->show("Could not complete request: "+(e.getMessage()==null?e.getClass().getSimpleName():e.getMessage())));}finally{if(conn!=null)conn.disconnect();}});
 }
 private static byte[] read(InputStream input,int limit)throws IOException{if(input==null)return new byte[0];try(InputStream in=input;ByteArrayOutputStream out=new ByteArrayOutputStream()){byte[] buf=new byte[8192];for(int n;(n=in.read(buf))!=-1;){if(out.size()+n>limit)throw new IOException("Response too large.");out.write(buf,0,n);}return out.toByteArray();}}
 private void show(String text){if(!isFinishing())status.setText(text);}
 @Override protected void onActivityResult(int request,int result,Intent data){super.onActivityResult(request,result,data);if(request==8&&result==RESULT_OK&&data!=null&&data.getData()!=null){Uri soundUri=data.getData();show("Loading custom sound...");workers.execute(()->{try{byte[] bytes=read(getContentResolver().openInputStream(soundUri),8*1024*1024);String encoded=Base64.encodeToString(bytes,Base64.NO_WRAP);main.post(()->{soundData=encoded;soundMode.setSelection(2);soundLabel.setText("Custom sound ready • volume "+soundVolume.getProgress()+"%");show("Sound selected. It will play when you broadcast.");});}catch(Exception e){main.post(()->show("Cannot load sound: "+e.getMessage()));}});return;}if(request!=7||result!=RESULT_OK||data==null||data.getData()==null)return;Uri uri=data.getData();imageLabel.setText("Preparing image…");workers.execute(()->{try{
  BitmapFactory.Options options=new BitmapFactory.Options();options.inJustDecodeBounds=true;try(InputStream in=getContentResolver().openInputStream(uri)){BitmapFactory.decodeStream(in,null,options);}if(options.outWidth<=0||options.outHeight<=0)throw new IOException("Choose a supported image.");int sample=1;while(options.outWidth/sample>2048||options.outHeight/sample>2048)sample*=2;options.inJustDecodeBounds=false;options.inSampleSize=sample;Bitmap bitmap;try(InputStream in=getContentResolver().openInputStream(uri)){bitmap=BitmapFactory.decodeStream(in,null,options);}if(bitmap==null)throw new IOException("Cannot decode image.");
  Matrix matrix=new Matrix();try(InputStream in=getContentResolver().openInputStream(uri)){int orientation=new ExifInterface(in).getAttributeInt(ExifInterface.TAG_ORIENTATION,1);switch(orientation){case 2:matrix.setScale(-1,1);break;case 3:matrix.setRotate(180);break;case 4:matrix.setScale(1,-1);break;case 5:matrix.setRotate(90);matrix.postScale(-1,1);break;case 6:matrix.setRotate(90);break;case 7:matrix.setRotate(270);matrix.postScale(-1,1);break;case 8:matrix.setRotate(270);break;}}catch(Exception ignored){}
  bitmap=Bitmap.createBitmap(bitmap,0,0,bitmap.getWidth(),bitmap.getHeight(),matrix,true);float factor=Math.min(1f,1024f/Math.max(bitmap.getWidth(),bitmap.getHeight()));if(factor<1)bitmap=Bitmap.createScaledBitmap(bitmap,Math.max(1,Math.round(bitmap.getWidth()*factor)),Math.max(1,Math.round(bitmap.getHeight()*factor)),true);ByteArrayOutputStream out=new ByteArrayOutputStream();bitmap.compress(bitmap.hasAlpha()?Bitmap.CompressFormat.PNG:Bitmap.CompressFormat.JPEG,90,out);String encoded=Base64.encodeToString(out.toByteArray(),Base64.NO_WRAP);int width=bitmap.getWidth(),height=bitmap.getHeight();main.post(()->{imageData=encoded;attachImage.setChecked(true);imageLabel.setText("Image ready • "+width+" × "+height);show("Image selected. Tap Preview to check the announcement.");});
 }catch(Exception e){main.post(()->imageLabel.setText("Cannot open image: "+e.getMessage()));}});}
 @Override public void onDestroy(){workers.shutdownNow();super.onDestroy();}
}
