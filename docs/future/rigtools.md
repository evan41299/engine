# RigTools plugin: status

Done: Rig Editor (markers -> mannequin skeleton -> bone heat -> rigged .glb, Try, Import), Sequencer pose tools
(FK, two-bone IK, BonePose tracks) and baking into animation packs. Open items below.

## Scope
- **Skeleton templates:** the Unreal mannequin (engine/anim/Mannequin.hpp) first; bone axes matched to UE's so
  mannequin clips need no rest-turn retarget.
- **Auto-rig a humanoid mesh:** place the template's joints from the mesh (landmarks: height, hips, shoulders,
  wrists, knees, ankles from the silhouette/slices; the user nudges markers), then skin weights (heat diffusion
  / geodesic voxel binding), max 4 bones a vertex (what the GPU skin reads).
- **Our own base mesh** (male/female/neutral), rigged to the template: the default character instead of the Dummy.
- **Weight painting, pose mode, clip preview** in a Rig mode viewport; export glTF (.glb).
- **Editor Animator preview** (scrub clips without Play) and a clip picker for Animator.clip.
- Later: IK (two-bone for feet/hands: ik_foot_*/ik_hand_* bones are already in the template), sockets as
  components (attach an entity to a bone), root motion, blend spaces / state machines, morph targets,
  more than 256 bones or 4 weights.
