#pragma once

namespace fc2vr::guide {
// Page zero is the illustrated controller layout. The first eight topics
// supplement the launcher's existing configuration-aware cards.
struct Topic { const char* title; const char* tips[4]; };
inline constexpr Topic topics[] = {
    {"Movement & body reset", {
        "Move with the left stick. Click it to sprint. Turn with the right stick. Push up to jump or down to crouch.",
        "Enable Going Prone in Comfort. Push down and release each time to crouch, lie flat, crouch again, then stand.",
        "Crawl with the left stick. Your body and holsters disappear while prone. Reach to the usual places to draw and fire.",
        "Body twisted after a crash? Face forward, squeeze both grips and hold the left stick click for one second to reset your view and body."}},
    {"Map & GPS", {
        "Press Y to open or close the map. Press B to change scale. Map Alternative changes the paper while keeping your position marker.",
        "With Enemy Alert on GPS enabled, a green gun means a nearby enemy is unaware of you.",
        "Yellow means the enemy is investigating a sound or disturbance. Red means they have targeted you in combat.",
        "On foot, grip with your right hand away from holsters to raise the monocular. Bring it to your eye and pull the right trigger to tag a location."}},
    {"Wristwatch & recovery", {
        "Tap X on foot to heal. In a vehicle, click the right stick instead. Press Y to answer a ringing phone.",
        "With the wristwatch enabled, free your right hand and bring it to your left wrist. Squeeze the right grip near the dial.",
        "Twist clockwise to add time in five-minute steps. Release to keep the time, repeat to add more, then press A to wait.",
        "At a safehouse, use the bed with A. Adjust the sleep time with the stick and confirm with A."}},
    {"Vehicle radio", {
        "In the driver's seat, holster your sidearm. Push the right stick down twice quickly to switch the radio on or off.",
        "Hold the right stick up for one second for the next track or down for one second for the previous one. Return to center between changes.",
        "Enable Radio after exit to keep the current track playing when you get out with X.",
        "Turn your head to locate the sound. Walk away to hear it fade or move closer to hear it again. Destroying the vehicle stops playback."}},
    {"Dashboard & driving tools", {
        "Where fitted, touch the radio buttons beside the GPS to switch power or skip tracks. Slide the amber marker with your thumb for volume. Tap R to fold the panel away or restore it.",
        "With Driver sidearm and speed hold on, grip the wheel or bars with one hand. Draw at your hip and release the accelerator before firing. Brake to cancel speed hold.",
        "Options > Nitro Boost has separate vehicle and fan boat switches. Hold the left stick down for 1 second or center it between double flicks.",
        "For manual barge repair, look into the open hatch and press A. Place the ratchet on the marker, make two sideways strokes and lift it clear."}},
    {"Custom controls & pickups", {
        "In left-handed mode, swap weapon and support hands, triggers and holster sides. Movement, turning and named face buttons stay in place.",
        "If arm-swing sprint is on, push forward on the movement stick and pump your arms. You can still click the stick to sprint.",
        "With grip interaction on, squeeze an empty grip at a door, save point or first-aid box. Point at a loose gun and press A to take it.",
        "Hold the grip to carry a loose weapon. Bring it to your chest to store it or release away from your body to drop it."}},
    {"Aiming & reloading", {
        "Raise the sights to your eye and pull the right trigger. In button mode press B to reload or hold B to clear a jam.",
        "For manual magazine reloads, remove the empty magazine, take a fresh one from your chest and insert it. Rack the action if empty.",
        "With physical jam clearing on supported pistols or the Ithaca, tap the weapon with an open support hand or shake it with both hands gripping.",
        "Hold the free support grip and tap the right stick click to hide or restore the gun. Hold the click for one second to reset your grip."}},
    {"Manual weapon actions", {
        "Choose manual loading by weapon class in VR Settings > Reloading. Check your slide or bolt button and shotgun pump settings there.",
        "With manual pumping enabled, grip the shotgun fore-end with the support hand. Pull back and push forward to chamber the next round.",
        "For a physical crossbow reload, take a bolt from your ammo pouch with the support hand. Set it at the front of the rail and pull back until it seats.",
        "With a manual mortar, aim with the right stick. In button mode, load an empty tube with B and fire with the right trigger."}},
    {"Weapons & holsters", {
        "Reach over your right shoulder for your primary weapon or left shoulder for your special weapon. Squeeze the right grip to draw.",
        "The right hip holds your sidearm and the left hip holds your machete. Feel for a short vibration near a holster.",
        "In Hold mode keep squeezing to hold the weapon. In Sticky mode press again at the holster to put it away. Use the left grip to steady the gun.",
        "Point at a loose weapon and check the replacement preview. Hold the right stick click to swap. Tap to cycle a drawn Sticky weapon."}},
    {"Hands & motion", {
        "Use A for doors, vehicles and computers. With grip interaction enabled, squeeze an empty hand at a door to open it.",
        "With climbing enabled, grip a ledge and pull yourself up. With NPC grabbing enabled, grip a person to drag, shove or pull them down.",
        "Swing the machete for a physical strike. If you chose trigger attacks, pull the weapon trigger instead.",
        "With the flashlight enabled, bring your support hand to your temple and pull its trigger to toggle the light."}},
    {"Grenades, IEDs & mortar", {
        "Hold X to change throwable. Grip the pouch on your support side, swing and release to throw. Release at your chest to put it back.",
        "In arc mode hold the support grip and trigger to aim. In button mode use the left trigger to throw.",
        "Draw the IED at your right hip. Touch a surface and pull the right trigger to attach it, or toss it in open space. Left trigger switches to the remote. Right trigger detonates.",
        "With the mortar planted, B changes shells. For manual loading, press Y to change the shell in hand and release it at the tube to fire."}},
    {"Driving & seats", {
        "Press A to enter and X to leave. Pull the weapon trigger to accelerate or the support trigger to brake and reverse.",
        "Steer with either stick. With motion steering enabled, grip the wheel or quad handlebars. Move a stick to take over.",
        "With A as handbrake, click the left stick to switch seats. Otherwise A switches seats and the left stick click brakes with motion steering.",
        "With motion steering and A handbrake both off, use the support grip to skid. B toggles headlights with the map closed. Y opens the map."}},
    {"Menus & shortcuts", {
        "Press Menu to pause. Use the left stick to browse, A to select and B to return. Find Controls Guide directly below VR Settings in Options.",
        "At the dealer, use the left stick to browse categories. Mark items with A, click the left stick to review, then press A to buy.",
        "This guide shows right-handed defaults. In VR Settings > Button mapping, select an action, release, then press the new button. Apply changes to save.",
        "On the PC, F8 recenters your view. Home and the arrow keys adjust smooth turn speed. F9 toggles stereo."}}
};
inline constexpr int count = 1 + sizeof(topics)/sizeof(Topic);
}
