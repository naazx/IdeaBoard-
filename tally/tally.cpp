#include "tally/tally.hpp"

#include <algorithm>
#include <unordered_map>

std::vector<RankRow> compute_ranking(const std::vector<Idea>& ideas,
                                     const std::vector<std::pair<std::string, std::string>>& votes) {
    std::unordered_map<std::string, int> votes_by_idea;
    for (const auto& vote : votes) {
        ++votes_by_idea[vote.second];
    }

    std::vector<RankRow> ranking;
    ranking.reserve(ideas.size());
    for (const Idea& idea : ideas) {
        ranking.push_back({0, idea.id, votes_by_idea[idea.id]});
    }

    std::sort(ranking.begin(), ranking.end(), [](const RankRow& left, const RankRow& right) {
        if (left.votes != right.votes) return left.votes > right.votes;
        return left.id < right.id;
    });

    int rank = 1;
    for (RankRow& row : ranking) {
        row.rank = rank++;
    }
    return ranking;
}
