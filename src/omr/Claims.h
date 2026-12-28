#pragma once

// 0.4.5 claims: what targeting, rules and baskets ask for, per actor, and how the asks are merged.
// No game types in here, so it can be tested outside the game.
//
// Nobody but the executor (omr/Actors.cpp) changes an actor's appearance. Everything else files claims in the actor's
// Book: "claimant X wants this piece / this component off (or on), in this mode". A claim exists while its reason
// holds and is withdrawn when it stops; the executor then gives back whatever no other claim still wants changed. No
// "previous appearance" is stored anywhere.
//
// Who wins, per worn piece or per component of a definition, highest first:
//   kForced      the user's own choice for this actor (menu, API)
//   kInterrupt   safety (combat, bleedout)
//   kBasket      a basket or API undress session
//   kRule        behaviour rules (Actors/*.json): by file priority, then file and rule order
//   kDefinition  the armour definition's own rules, layers and defaults
// Within a tier the higher priority wins, then the lower order number. There is no blending.
// A rule claim with "exclusive" switches off the other rule claims of its category that rank below it.
// Mode: when the winner hides and any claim that also hides the same thing (and is not switched off) is real, the
// result is real: "really unequipped" includes "not visible".
#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace OMR::Claims
{
	enum class Tier : std::uint8_t
	{
		kDefinition = 0,
		kRule       = 1,
		kBasket     = 2,
		kInterrupt  = 3,
		kForced     = 4
	};

	enum class Mode : std::uint8_t
	{
		kVisual = 0,
		kReal   = 1
	};

	// biped slot bits (bit 0 = slot 30)
	constexpr std::uint32_t kHeadSlots = (1u << 0) | (1u << 1) | (1u << 11) | (1u << 12) | (1u << 13);  // 30 31 41 42 43
	constexpr std::uint32_t kBodySlot  = 1u << 2;                                                       // 32
	constexpr std::uint32_t kHandSlots = (1u << 3) | (1u << 4);                                         // 33 34
	constexpr std::uint32_t kFeetSlots = (1u << 7) | (1u << 8);                                         // 37 38
	constexpr std::uint32_t kLegSlots  = (1u << 19) | (1u << 22) | (1u << 23);                          // 49 52 53

	// The undress part of a whole worn piece, from the slots it fills (the names the armour definitions use).
	[[nodiscard]] inline const char* PartOf(std::uint32_t a_slots)
	{
		if (a_slots & kBodySlot) {
			return "top";
		}
		if (a_slots & kHeadSlots) {
			return "head";
		}
		if ((a_slots & kHandSlots) && !(a_slots & ~kHandSlots)) {
			return "hands";
		}
		if ((a_slots & kFeetSlots) && !(a_slots & ~kFeetSlots)) {
			return "feet";
		}
		if (a_slots & kLegSlots) {
			return "bottom";
		}
		return "top";
	}

	[[nodiscard]] inline std::string Lower(std::string a_text)
	{
		std::transform(a_text.begin(), a_text.end(), a_text.begin(), [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
		return a_text;
	}

	// A worn piece (one armour item) as the claims see it.
	struct Piece
	{
		std::uint32_t            form  = 0;  // the armour's form id
		std::uint32_t            slots = 0;  // biped slots it fills
		std::vector<std::string> keywords;   // the armour's keywords (editor ids, lower case)
		std::string              part;       // PartOf(slots)
	};

	// A component of an armour definition.
	struct Component
	{
		std::string definition;  // the definition's file name
		std::string id;
		std::string layer;
	};

	// What a claim is about. Piece claims (all / slots / keywords / forms / parts) are about whole worn pieces;
	// component claims (definition + layer or component) are about the components of one armour definition.
	struct What
	{
		bool                       all   = false;  // every worn piece
		std::uint32_t              slots = 0;
		std::vector<std::string>   keywords;       // lower case
		std::vector<std::uint32_t> forms;
		std::vector<std::string>   parts;
		std::string                definition;     // a definition file: with layer and / or component, or alone (all of it)
		std::string                layer;
		std::string                component;

		[[nodiscard]] bool AboutComponents() const { return !definition.empty(); }
		[[nodiscard]] bool Empty() const
		{
			return !all && !slots && keywords.empty() && forms.empty() && parts.empty() && definition.empty();
		}
		bool operator==(const What&) const = default;
	};

	[[nodiscard]] inline bool Matches(const What& a_what, const Piece& a_piece)
	{
		if (a_what.AboutComponents()) {
			return false;
		}
		if (a_what.all || (a_what.slots & a_piece.slots)) {
			return true;
		}
		if (std::find(a_what.forms.begin(), a_what.forms.end(), a_piece.form) != a_what.forms.end()) {
			return true;
		}
		if (std::find(a_what.parts.begin(), a_what.parts.end(), a_piece.part) != a_what.parts.end()) {
			return true;
		}
		for (const auto& keyword : a_what.keywords) {
			if (std::find(a_piece.keywords.begin(), a_piece.keywords.end(), keyword) != a_piece.keywords.end()) {
				return true;
			}
		}
		return false;
	}

	[[nodiscard]] inline bool Matches(const What& a_what, const Component& a_component)
	{
		if (!a_what.AboutComponents() || Lower(a_what.definition) != Lower(a_component.definition)) {
			return false;
		}
		if (a_what.layer.empty() && a_what.component.empty()) {
			return true;  // the whole definition
		}
		return (!a_what.component.empty() && a_what.component == a_component.id) || (!a_what.layer.empty() && a_what.layer == a_component.layer);
	}

	struct Claim
	{
		std::string claimant;              // "rule:<file>#<id>", "def:<file>", "basket:<ref>", "api:<tag>"
		Tier        tier      = Tier::kRule;
		int         priority  = 0;
		std::size_t order     = 0;
		What        what;
		bool        hide      = true;      // wants it off; false: wants it on
		Mode        mode      = Mode::kVisual;
		std::string category;              // rule claims: the rule file's "category"
		bool        exclusive = false;
		bool        operator==(const Claim&) const = default;
	};

	struct Decision
	{
		bool        decided = false;  // some claim is about it
		bool        hide    = false;
		Mode        mode    = Mode::kVisual;
		std::string claimant;         // the winner
		Tier        tier    = Tier::kDefinition;
	};

	// One actor's claims.
	class Book
	{
	public:
		// Replaces everything a_claimant asks for. True: something changed.
		bool Set(const std::string& a_claimant, std::vector<Claim> a_claims)
		{
			for (auto& claim : a_claims) {
				claim.claimant = a_claimant;
			}
			std::vector<Claim> old;
			for (const auto& claim : m_claims) {
				if (claim.claimant == a_claimant) {
					old.push_back(claim);
				}
			}
			if (old == a_claims) {
				return false;
			}
			std::erase_if(m_claims, [&](const Claim& a_claim) { return a_claim.claimant == a_claimant; });
			m_claims.insert(m_claims.end(), a_claims.begin(), a_claims.end());
			Rank();
			return true;
		}

		bool Withdraw(const std::string& a_claimant) { return Set(a_claimant, {}); }

		// Withdraws every claimant whose name starts with a_prefix ("rule:", "basket:"). True: something went.
		bool WithdrawPrefix(const std::string& a_prefix)
		{
			const auto before = m_claims.size();
			std::erase_if(m_claims, [&](const Claim& a_claim) { return a_claim.claimant.rfind(a_prefix, 0) == 0; });
			if (m_claims.size() != before) {
				Rank();
			}
			return m_claims.size() != before;
		}

		[[nodiscard]] bool Has(const std::string& a_claimant) const
		{
			return std::any_of(m_claims.begin(), m_claims.end(), [&](const Claim& a_claim) { return a_claim.claimant == a_claimant; });
		}
		[[nodiscard]] bool HasPrefix(const std::string& a_prefix) const
		{
			return std::any_of(m_claims.begin(), m_claims.end(), [&](const Claim& a_claim) { return a_claim.claimant.rfind(a_prefix, 0) == 0; });
		}
		[[nodiscard]] bool                      Empty() const { return m_claims.empty(); }
		[[nodiscard]] const std::vector<Claim>& All() const { return m_claims; }
		// switched off by a higher "exclusive" rule claim of the same category (same index as All())
		[[nodiscard]] bool Suppressed(std::size_t a_index) const { return a_index < m_off.size() && m_off[a_index]; }

		[[nodiscard]] Decision For(const Piece& a_piece) const { return Decide(a_piece); }
		[[nodiscard]] Decision For(const Component& a_component) const { return Decide(a_component); }

		bool operator==(const Book& a_other) const { return m_claims == a_other.m_claims; }

	private:
		// a ranks above b
		[[nodiscard]] static bool Above(const Claim& a, const Claim& b)
		{
			if (a.tier != b.tier) {
				return a.tier > b.tier;
			}
			if (a.priority != b.priority) {
				return a.priority > b.priority;
			}
			return a.order < b.order;
		}

		void Rank()
		{
			m_off.assign(m_claims.size(), false);
			// per category: the highest exclusive rule claim
			std::map<std::string, const Claim*> top;
			for (const auto& claim : m_claims) {
				if (claim.tier == Tier::kRule && claim.exclusive) {
					auto& best = top[claim.category];
					if (!best || Above(claim, *best)) {
						best = &claim;
					}
				}
			}
			for (std::size_t i = 0; i < m_claims.size(); ++i) {
				const auto& claim = m_claims[i];
				if (claim.tier != Tier::kRule) {
					continue;
				}
				const auto it = top.find(claim.category);
				if (it != top.end() && it->second->claimant != claim.claimant && Above(*it->second, claim)) {
					m_off[i] = true;
				}
			}
		}

		template <class T>
		[[nodiscard]] Decision Decide(const T& a_thing) const
		{
			Decision     out;
			const Claim* winner = nullptr;
			bool         real   = false;
			for (std::size_t i = 0; i < m_claims.size(); ++i) {
				const auto& claim = m_claims[i];
				if (m_off[i] || !Matches(claim.what, a_thing)) {
					continue;
				}
				if (!winner || Above(claim, *winner)) {
					winner = &claim;
				}
				real = real || (claim.hide && claim.mode == Mode::kReal);
			}
			if (winner) {
				out.decided  = true;
				out.hide     = winner->hide;
				out.mode     = winner->hide && real ? Mode::kReal : Mode::kVisual;
				out.claimant = winner->claimant;
				out.tier     = winner->tier;
			}
			return out;
		}

		std::vector<Claim> m_claims;
		std::vector<bool>  m_off;
	};

	[[nodiscard]] inline const char* TierName(Tier a_tier)
	{
		switch (a_tier) {
		case Tier::kForced:
			return "forced";
		case Tier::kInterrupt:
			return "interrupt";
		case Tier::kBasket:
			return "basket";
		case Tier::kRule:
			return "rule";
		default:
			return "definition";
		}
	}

	// One line for logs and the menu: "slots 30 31, keyword armorheavy".
	[[nodiscard]] inline std::string Describe(const What& a_what)
	{
		std::string out;
		const auto  add = [&](const std::string& a_text) { out += (out.empty() ? "" : ", ") + a_text; };
		if (a_what.all) {
			add("everything worn");
		}
		if (a_what.slots) {
			std::string slots = "slots";
			for (int bit = 0; bit < 32; ++bit) {
				if (a_what.slots & (1u << bit)) {
					slots += " " + std::to_string(bit + 30);
				}
			}
			add(slots);
		}
		for (const auto& part : a_what.parts) {
			add("part " + part);
		}
		for (const auto& keyword : a_what.keywords) {
			add("keyword " + keyword);
		}
		if (!a_what.forms.empty()) {
			add(std::to_string(a_what.forms.size()) + " armour form(s)");
		}
		if (a_what.AboutComponents()) {
			add(a_what.definition + (a_what.layer.empty() ? "" : " layer " + a_what.layer) + (a_what.component.empty() ? "" : " component " + a_what.component));
		}
		return out.empty() ? "nothing" : out;
	}
}
