Scriptname OMR Hidden
{Open Mesh Replacer 0.4.5: script access to baskets and undressing of other actors.
 The functions exist only while OpenMeshReplacer.dll is loaded with bActors = 1 ([Actors] in OpenMeshReplacer.ini).
 Compile to Data/Scripts/OMR.pex. Every call only queues the request: it is carried out in the player's next update.
 Wait for the mod event to know that it happened.

 Mod events (RegisterForModEvent; Event OnX(string eventName, string strArg, float numArg, Form sender)):
   OMR_UndressStart, OMR_Undressed, OMR_RedressStart, OMR_Redressed, OMR_BasketAssigned, OMR_BasketBusy
   sender: the actor. strArg: the basket's form id as 8 hex digits, "" without a basket. numArg: 0 visual, 1 real.

 "real" (the player 0.5.3, NPCs 0.5.4): the items are unequipped too, once the clips have ended, and stay in the inventory.
 numArg and GetUndressMode say what was done, not what was asked for: 1 / "real" when at least one item is unequipped (it
 can be impossible, or switched off with bRealUndressNpcs = 0). Only OMR_UndressStart says what is planned. For NPCs all of
 it goes back on when the session ends: Redress, the basket used again, a fight (baskets), the actor unloads, a load.
 The mod events, IsUndressed and GetUndressMode also tell about the player's own use of a basket (0.5.3);
 UseBasket, Undress and Redress are for other actors only.}

; The actor uses the anchored OMR basket, exactly as if it had activated it: undress into it, or dress from it when
; its clothes are in it. False: akBasket or akWho is None. Whether the basket was free is told by the events.
bool Function UseBasket(ObjectReference akBasket, Actor akWho) native global

; Undresses the actor without a basket. asMode: "visual" or "real". asParts: "head", "hands", "feet", "top",
; "bottom"; an empty array = everything. An actor that is really undressed gets dressed first. Stays until Redress (combat does not end it).
Function Undress(Actor akWho, String asMode, String[] asParts) native global

; Ends the actor's undress session (from Undress or from a basket) and frees its basket.
Function Redress(Actor akWho) native global

; True while OMR has the actor undressed (by a basket or by Undress).
bool Function IsUndressed(Actor akWho) native global

; "" when not undressed, else "visual" or "real" (something is really unequipped).
String Function GetUndressMode(Actor akWho) native global

; Makes akWho the owner of the anchored basket (None: it has no owner any more). An actor owns one basket.
bool Function AssignBasket(ObjectReference akBasket, Actor akWho) native global

; The basket the actor owns, or None.
ObjectReference Function GetAssignedBasket(Actor akWho) native global

; The actor whose clothes are in the basket, or None (the player's own clothes are not reported here).
Actor Function GetBasketOccupant(ObjectReference akBasket) native global

; ── How worn an item looks (0.5.7). These work whatever bActors says. ────────────────────────────────────────────────
; OMR draws rust, dents, scuffs, stains and cracks on worn armour; it does not decide when. afWear: 0.0 = as new,
; 1.0 = ruined. aiStage: 0 clean, 1 used, 2 worn, 3 damaged, 4 ruined (from 0.25, 0.5, 0.75 and 0.95). akArmor None:
; everything worn. aiPattern: 0 to 99, or -1: OMR picks one, and another after each repair.
; Only the player in this version (false for others). Nothing is kept in the save: send your values again when the mod
; event OMR_WearAsk comes (after every load).
;
; Without OMR.pex, and without asking whether OMR is installed, by mod event (sent from the armour; from the player:
; everything worn; strArg: the pattern, or ""):
;   MyCuirass.SendModEvent("OMR_SetWear", "", 0.4)
;   MyCuirass.SendModEvent("OMR_SetWearStage", "", 3.0)
;   MyCuirass.SendModEvent("OMR_ClearWear")
bool Function SetArmorWear(Actor akWho, Armor akArmor, float afWear, int aiPattern = -1) native global
bool Function SetArmorWearStage(Actor akWho, Armor akArmor, int aiStage, int aiPattern = -1) native global

; Takes back what was sent for the item (None: for every item, by any mod). The durability mod's condition counts again.
bool Function ClearArmorWear(Actor akWho, Armor akArmor) native global

; What is shown now, whoever said it. -1: the item is not worn.
float Function GetArmorWear(Actor akWho, Armor akArmor) native global
int Function GetArmorWearStage(Actor akWho, Armor akArmor) native global
