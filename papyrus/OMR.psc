Scriptname OMR Hidden
{Open Mesh Replacer 0.4.5: script access to baskets and undressing of other actors.
 The functions exist only while OpenMeshReplacer.dll is loaded with bActors = 1 ([Actors] in OpenMeshReplacer.ini).
 Compile to Data/Scripts/OMR.pex. Every call only queues the request: it is carried out in the player's next update.
 Wait for the mod event to know that it happened.

 Mod events (RegisterForModEvent; Event OnX(string eventName, string strArg, float numArg, Form sender)):
   OMR_UndressStart, OMR_Undressed, OMR_RedressStart, OMR_Redressed, OMR_BasketAssigned, OMR_BasketBusy
   sender: the actor. strArg: the basket's form id as 8 hex digits, "" without a basket. numArg: 0 visual, 1 real.

 For NPCs "real" is accepted and reported, but nothing is unequipped. For the player (0.5.3) a basket set to "real" does
 unequip. The mod events, IsUndressed and GetUndressMode also tell about the player's own use of a basket (0.5.3);
 UseBasket, Undress and Redress are for other actors only.}

; The actor uses the anchored OMR basket, exactly as if it had activated it: undress into it, or dress from it when
; its clothes are in it. False: akBasket or akWho is None. Whether the basket was free is told by the events.
bool Function UseBasket(ObjectReference akBasket, Actor akWho) native global

; Undresses the actor without a basket. asMode: "visual" or "real". asParts: "head", "hands", "feet", "top",
; "bottom"; an empty array = everything. Stays until Redress (combat does not end it).
Function Undress(Actor akWho, String asMode, String[] asParts) native global

; Ends the actor's undress session (from Undress or from a basket) and frees its basket.
Function Redress(Actor akWho) native global

; True while OMR has the actor undressed (by a basket or by Undress).
bool Function IsUndressed(Actor akWho) native global

; "" when not undressed, else "visual" or "real" (the mode that was asked for).
String Function GetUndressMode(Actor akWho) native global

; Makes akWho the owner of the anchored basket (None: it has no owner any more). An actor owns one basket.
bool Function AssignBasket(ObjectReference akBasket, Actor akWho) native global

; The basket the actor owns, or None.
ObjectReference Function GetAssignedBasket(Actor akWho) native global

; The actor whose clothes are in the basket, or None (the player's own clothes are not reported here).
Actor Function GetBasketOccupant(ObjectReference akBasket) native global
