using System;
using System.Globalization;
using System.Linq;
using System.Numerics;

using Pikzel;

// Scripts for the hierarchy, prefab and audio tests (ScriptHierarchyTests.cpp).
namespace Tests {

// On its first update, on an entity with a child "Hand" at (1, 0, 0): lists its children, moves the
// root entity "Item" under Hand keeping its place, then back to the root keeping its Transform,
// then tries to put itself under its own child.
public class HierarchyScript : Script {
   private bool _isDone;

   protected override void OnUpdate(float deltaTime) {
      if (_isDone) {
         return;
      }
      _isDone = true;
      Entity hand = Entity.FindChild("Hand");
      Entity item = Entity.FindByName("Item");
      Log.Info($"Hierarchy children={string.Join(",", Entity.GetChildren().Select(child => child.Name))} handParent='{hand.Parent.Name}' rootParent='{Entity.Parent.Name}' missing={Entity.FindChild("Nobody").IsNull}");

      item.SetParent(hand);
      Log.Info($"Hierarchy kept parent='{item.Parent.Name}' world={Format(item.WorldTranslation)} local={Format(item.Translation)}");

      item.SetParent(Entity.Null, keepWorldTransform: false);
      Log.Info($"Hierarchy moved parent='{item.Parent.Name}' world={Format(item.WorldTranslation)}");

      Entity.SetParent(hand);
      Log.Info($"Hierarchy cycle parent='{Entity.Parent.Name}'");

      Entity crowd = Entity.FindByName("Crowd");
      Entity[] many = crowd.GetChildren();
      Log.Info($"Hierarchy crowd={many.Length} last='{many[^1].Name}'");
   }

   private static string Format(Vector3 vector) {
      return string.Create(CultureInfo.InvariantCulture, $"({vector.X:0.###},{vector.Y:0.###},{vector.Z:0.###})");
   }
}


// On its first update, instantiates Bullet at (0, 5, 0) and fires it along +X, and instantiates
// it again under its own entity; then instantiates a Prefab that names nothing.
public class PrefabScript : Script {
   public Prefab Bullet;
   private bool _isDone;

   protected override void OnUpdate(float deltaTime) {
      if (_isDone) {
         return;
      }
      _isDone = true;
      Entity bullet = Bullet.Instantiate(new Vector3(0.0f, 5.0f, 0.0f), Quaternion.CreateFromAxisAngle(Vector3.UnitY, MathF.PI / 2.0f));
      RigidBody body = bullet.RigidBody;
      body.LinearVelocity = new Vector3(10.0f, 0.0f, 0.0f);
      Vector3 at = bullet.WorldTranslation;
      Log.Info(string.Create(CultureInfo.InvariantCulture, $"Prefab spawned name='{bullet.Name}' at=({at.X:0.###},{at.Y:0.###},{at.Z:0.###}) children={string.Join(",", bullet.GetChildren().Select(child => child.Name))} parent='{bullet.Parent.Name}'"));

      Entity child = Bullet.Instantiate(Entity);
      Log.Info($"Prefab child name='{child.Name}' parent='{child.Parent.Name}'");

      Entity nothing = Prefab.Null.Instantiate(Entity.Null);
      Log.Info($"Prefab null={nothing.IsNull}");
   }
}


// Plays the AudioEmitter on the entity named "Speaker", and a one-shot from it, and tries to play
// one on its own entity, which has none, and a one-shot of no clip, every update.
public class AudioScript : Script {
   public AudioClip Step = new(new AssetId(0xa0d10, 1));

   protected override void OnUpdate(float deltaTime) {
      AudioEmitter speaker = Entity.FindByName("Speaker").Get<AudioEmitter>();
      bool wasPlaying = speaker.IsPlaying;
      speaker.Play();
      speaker.PlayOneShot(Step, 0.5f, 1.1f);
      Log.Info($"Audio was={wasPlaying} now={speaker.IsPlaying}");
      Entity.Get<AudioEmitter>().Play();
      speaker.PlayOneShot(AudioClip.Null);
   }
}


// Sets the Music bus's volume and mutes it, as an options screen would, tries to set a volume below
// zero, and logs what the Music and Effects buses are left at.
public class AudioBusScript : Script {
   protected override void OnCreate() {
      Audio.Music.Volume = 0.5f;
      Audio.Music.IsMuted = true;
      Audio.Music.Volume = -1.0f;
      Log.Info($"Bus volume={Audio.Music.Volume} muted={Audio.Music.IsMuted} effects={Audio.Effects.Volume} {Audio.Effects.IsMuted}");
   }
}

}
