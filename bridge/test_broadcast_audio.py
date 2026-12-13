import array,base64,io,math,time,unittest,wave
import broadcast_audio as audio

class BroadcastAudioTests(unittest.TestCase):
 def test_silent_default(self):
  self.assertEqual(audio.Player().chunk(audio.prepare({})),b'\0\0'*9600)
 def test_quiet_tone_bounded_and_finite(self):
  options=audio.prepare({'mode':'tone','volume':20});samples=array.array('h');samples.frombytes(base64.b64decode(options['pcm']))
  self.assertEqual(len(samples),5*48000);self.assertLessEqual(max(map(abs,samples)),1600)
  options['started']=time.time()-6
  self.assertEqual(audio.Player().chunk(options),b'\0\0'*9600)
 def test_repeat_and_zero_volume(self):
  options=audio.prepare({'mode':'tone','volume':20,'loop':True});options['started']=time.time()-6
  self.assertNotEqual(audio.Player().chunk(options),b'\0\0'*9600)
  options=audio.prepare({'mode':'tone','volume':0});self.assertEqual(audio.Player().chunk(options),b'\0\0'*9600)
 def test_custom_normalized_and_decoded(self):
  buf=io.BytesIO()
  with wave.open(buf,'wb') as out:
   out.setnchannels(1);out.setsampwidth(2);out.setframerate(48000);out.writeframes(array.array('h',(int(30000*math.sin(i*.1)) for i in range(48000))).tobytes())
  options=audio.prepare({'mode':'custom','data':base64.b64encode(buf.getvalue()).decode(),'volume':20});samples=array.array('h');samples.frombytes(base64.b64decode(options['pcm']))
  self.assertGreater(len(samples),47000);self.assertLessEqual(max(map(abs,samples)),3200)
 def test_invalid_sound_rejected(self):
  for data in ({'mode':'other'},{'mode':'tone','volume':101},{'mode':'custom','data':'invalid!'}):
   with self.assertRaises(ValueError):audio.prepare(data)

if __name__=='__main__':unittest.main()
