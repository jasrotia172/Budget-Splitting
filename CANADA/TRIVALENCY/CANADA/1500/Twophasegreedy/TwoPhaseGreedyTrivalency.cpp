#include <iostream>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <string>
#include <queue>
#include <limits>
#include <cctype>
#include <random>
#include <cfloat>
#include <chrono>

using namespace std;

fstream fout;

static mt19937 rng(random_device{}());

// Directed graph: user_1 -> user_2
unordered_map<int, vector<int>> social_adj;

// Node degrees (OUT-degree, since edges are user_1 -> user_2)
unordered_map<int, int> node_degree;

// Set of all social network users (V)
unordered_set<int> social_network_users;

// Directed IC graph with dataset probabilities
unordered_map<int, vector<pair<int,double>>> social_graph_prob;

// Sum of degrees: Σ deg(v)
double SUM_DEG = 0.0;

// Paper constant
const double K_COST = 1000.0;

struct Billboard
{
    int id;
    double latitude;
    double longitude;
    string start_time;
    string end_time;
    double influence;
    int num_influence;
    double cost;
};

// Structure to represent an Advertiser
struct Advertiser
{
    int id;
    double demand_bb;
    double demand_sn;
    double payment_bb;
    double payment_sn;
    double total_demand;
    double total_payment;
    double payment_demand_ratio;
};

// Structure to represent allocation for an advertiser
struct Allocation
{
    unordered_set<int> billboard_slots;
    unordered_set<int> seed_nodes;
    double current_influence;
    double remaining_budget;
};

struct PQItem
{
    int id;
    double score; // marginal gain / cost
    bool isSeed;  // true = seed, false = billboard
};

struct PQCompare
{
    bool operator()(const PQItem &a, const PQItem &b) const
    {
        return a.score < b.score; // max-heap
    }
};

// Global data structures
vector<Billboard> billboards;
vector<Advertiser> advertisers;
unordered_map<int, vector<int>> social_graph; // Directed IC graph: u -> v
unordered_map<int, unordered_map<int, double>> user_billboard_influence;

// Separate billboard users from social network users
unordered_set<int> billboard_users; // Users influenced by billboards (51K+)
unordered_map<int, int> node_degrees;

extern vector<Billboard> billboards;
extern unordered_set<int> social_network_users;

// Function to parse CSV files
vector<vector<string>> parseCSV(const string &filename)
{
    vector<vector<string>> data;
    ifstream file(filename);

    if (!file.is_open())
    {
        cerr << "Error: Could not open file " << filename << "\n";
        return data;
    }

    string line;
    getline(file, line);

    while (getline(file, line))
    {
        vector<string> row;
        stringstream ss(line);
        string cell;

        while (getline(ss, cell, ','))
        {
            row.push_back(cell);
        }
        data.push_back(row);
    }

    file.close();
    return data;
}

void loadBillboardData(const string &filename)
{
    ifstream file(filename);
    if (!file.is_open())
    {
        cerr << "Error: Could not open " << filename << "\n";
        return;
    }

    billboards.clear();

    string line;
    getline(file, line); // skip header

    int csv_row_number = 2; // first data row = row 2

    while (getline(file, line))
    {
        if (line.empty())
        {
            csv_row_number++;
            continue;
        }

        stringstream ss(line);
        vector<string> cols;
        string cell;

        while (getline(ss, cell, ','))
            cols.push_back(cell);

        // Need at least B_Cost column (index 10)
        if (cols.size() < 11)
        {
            cerr << "Skipping malformed row " << csv_row_number << "\n";
            csv_row_number++;
            continue;
        }

        try
        {
            Billboard bb;
            bb.id = csv_row_number;     // ✅ row number as billboard ID
            bb.cost = stod(cols[10]);   // ✅ B_Cost

            billboards.push_back(bb);
        }
        catch (...)
        {
            cerr << "Failed parsing billboard at row " << csv_row_number << "\n";
        }

        csv_row_number++;
    }

    file.close();

    fout << "Loaded billboard data:\n";
    fout << "  Total billboard slots: " << billboards.size() << "\n";
    fout << "  Billboard ID = CSV row number (starting from 2)\n";
}


void loadSocialNetworkData(const string &filename)
{
    auto data = parseCSV(filename);

    social_graph.clear();        // optional legacy
    social_graph_prob.clear();   // MAIN graph
    social_network_users.clear();
    node_degrees.clear();

    int total_edges = 0;

    for (const auto &row : data)
    {
        // Expected: User1, User2, Weight
        if (row.size() >= 3)
        {
            try
            {
                int u = stoi(row[0]);
                int v = stoi(row[1]);
                double p = stod(row[2]);   // 🔴 USE AS-IS

                // (Optional safety only)
                if (p < 0.0) p = 0.0;
                if (p > 1.0) p = 1.0;

                social_graph_prob[u].push_back({v, p});

                social_network_users.insert(u);
                social_network_users.insert(v);

                node_degrees[u]++;   // OUT-degree
                total_edges++;
            }
            catch (...)
            {
                continue;
            }
        }
    }

    for (int u : social_network_users)
        if (!node_degrees.count(u))
            node_degrees[u] = 0;

    SUM_DEG = 0.0;
    for (auto &p : node_degrees)
        SUM_DEG += p.second;

    fout << "Loaded social network (IC with dataset probabilities)\n";
    fout << "|V| = " << social_network_users.size()
         << ", |E| = " << total_edges
         << ", Σdeg = " << SUM_DEG << "\n";
}

void loadUserBillboardInfluence(const string &filename)
{
    ifstream file(filename);
    if (!file.is_open())
    {
        cerr << "Error: Could not open " << filename << "\n";
        return;
    }

    user_billboard_influence.clear();

    string line;
    getline(file, line); // skip header

    while (getline(file, line))
    {
        if (line.empty())
            continue;

        stringstream ss(line);
        string userStr, mapStr;

        // ---------- User ID ----------
        getline(ss, userStr, ',');

        int user;
        try
        {
            user = stoi(userStr);
        }
        catch (...)
        {
            continue;
        }

        // ---------- Influence map ----------
        getline(ss, mapStr);

        // Ignore empty influence sets
        if (mapStr.find("set()") != string::npos)
            continue;

        // Remove quotes
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '"'), mapStr.end());

        // Remove braces
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '{'), mapStr.end());
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '}'), mapStr.end());

        stringstream mapSS(mapStr);
        string pairStr;

        while (getline(mapSS, pairStr, ','))
        {
            stringstream pairSS(pairStr);
            string bbRowStr, probStr;

            if (!getline(pairSS, bbRowStr, ':'))
                continue;
            if (!getline(pairSS, probStr))
                continue;

            try
            {
                // 🔴 Billboard ID IS CSV ROW NUMBER
                int billboard_id = stoi(bbRowStr);
                double prob = stod(probStr);

                // Clamp probability
                if (prob < 0.0)
                    prob = 0.0;
                if (prob > 1.0)
                    prob = 1.0;

                user_billboard_influence[user][billboard_id] = prob;
            }
            catch (...)
            {
                continue;
            }
        }
    }

    file.close();

    fout << "Loaded user–billboard influence for "
         << user_billboard_influence.size()
         << " users (Billboard ID = CSV row number)" << "\n";
}

// Calculate billboard influence I(S) using Independent Cascade probability model
double calculateBillboardInfluence(const unordered_set<int> &billboard_slots)
{
    if (billboard_slots.empty())
        return 0.0;

    double total_influence = 0.0;

    // For each user, calculate probability of being influenced
    for (const auto &entry : user_billboard_influence)
    {
        const unordered_map<int, double> &billboard_map = entry.second;

        double prob_not_influenced = 1.0;

        for (int bb_id : billboard_slots)
        {
            auto it = billboard_map.find(bb_id);
            if (it != billboard_map.end())
            {
                prob_not_influenced *= (1.0 - it->second);
            }
        }

        double prob_influenced = 1.0 - prob_not_influenced;
        total_influence += prob_influenced;
    }

    return total_influence;
}

// Trivalency MODEL FOR INFLUENCE OF SOCIAL NETWORK
double simulateIC_Trivalency(
    const unordered_set<int> &seed_nodes,
    int monte_carlo_simulations = 1000)
{
    if (seed_nodes.empty())
        return 0.0;

    // Random generator (fixed seed for reproducibility)
    mt19937 gen(42);
    uniform_real_distribution<> dis(0.0, 1.0);

    double avg_influence = 0.0;

    for (int sim = 0; sim < monte_carlo_simulations; sim++)
    {
        unordered_set<int> activated;
        queue<int> q;

        /* ---- Initialize with seed nodes ---- */
        for (int s : seed_nodes)
        {
            activated.insert(s);
            q.push(s);
        }

        /* ---- Independent Cascade diffusion ---- */
        while (!q.empty())
        {
            int u = q.front();
            q.pop();

            auto it = social_graph_prob.find(u);
            if (it == social_graph_prob.end())
                continue;

            // Each outgoing edge gets one activation attempt
            for (const auto &edge : it->second)
            {
                int v = edge.first;
                double prob = edge.second;   // 🔴 dataset probability (AS-IS)

                if (!activated.count(v) && dis(gen) < prob)
                {
                    activated.insert(v);
                    q.push(v);
                }
            }
        }

        avg_influence += activated.size();
    }

    return avg_influence / monte_carlo_simulations;
}


// Calculate interaction effect Ψ(S, P)
double calculateInteractionEffect(
    const unordered_set<int> &billboard_slots,
    const unordered_set<int> &seed_nodes)
{
    if (billboard_slots.empty() || seed_nodes.empty())
        return 0.0;

    double interaction = 0.0;
    double delta = 0.5; // interaction strength (δ) — kept as-is

    for (const auto &entry : user_billboard_influence)
    {
        int user_id = entry.first;
        const unordered_map<int, double> &billboard_map = entry.second;

        /* ---- Billboard activation probability ---- */
        double prob_bb_not = 1.0;
        for (int bb_id : billboard_slots)
        {
            auto it = billboard_map.find(bb_id);
            if (it != billboard_map.end())
                prob_bb_not *= (1.0 - it->second);
        }
        double prob_bb = 1.0 - prob_bb_not;

        /* ---- Social activation probability (IC with dataset probs) ---- */
        double prob_sn_not = 1.0;

        for (int seed : seed_nodes)
        {
            auto git = social_graph_prob.find(seed);
            if (git == social_graph_prob.end())
                continue;

            for (const auto &edge : git->second)
            {
                int neighbor = edge.first;
                double prob = edge.second;   // 🔴 dataset probability

                if (neighbor == user_id)
                    prob_sn_not *= (1.0 - prob);
            }
        }

        double prob_sn = 1.0 - prob_sn_not;

        interaction += prob_bb * prob_sn;
    }

    return interaction;
}

// Calculate total influence Φ(S, P) = I(S) + I^G(P) + Ψ(S, P)
double calculateTotalInfluence(
    const unordered_set<int> &billboard_slots,
    const unordered_set<int> &seed_nodes)
{
    double billboard_inf = calculateBillboardInfluence(billboard_slots);
    double social_inf = simulateIC_Trivalency(seed_nodes);
    double interaction = calculateInteractionEffect(billboard_slots, seed_nodes);

    return billboard_inf + social_inf + interaction;
}
// Helpers
vector<int> toVector(const unordered_set<int> &s)
{
    return vector<int>(s.begin(), s.end());
}

vector<int> pickRandomK(const vector<int> &universe, int k)
{
    vector<int> v = universe;
    shuffle(v.begin(), v.end(), rng);
    if ((int)v.size() > k)
        v.resize(k);
    return v;
}

vector<int> vectorDifference(const vector<int> &A, const vector<int> &B)
{
    unordered_set<int> setB(B.begin(), B.end());
    vector<int> out;
    for (int x : A)
        if (!setB.count(x))
            out.push_back(x);
    return out;
}

double Phi(const vector<int> &bvec, const vector<int> &svec)
{
    unordered_set<int> b(bvec.begin(), bvec.end());
    unordered_set<int> s(svec.begin(), svec.end());
    return calculateTotalInfluence(b, s);
}

/* ================= COST FUNCTIONS ================= */

double C_BS(int billboard_id)
{
    for (auto &bb : billboards)
        if (bb.id == billboard_id)
            return bb.cost;

    return DBL_MAX;
}

double C_G(int seed_id)
{

    if (!node_degrees.count(seed_id) || SUM_DEG <= 0)
        return DBL_MAX;

    double deg_u = node_degrees.at(seed_id);
    double V_size = social_network_users.size();

    return (80.0*(double)V_size / SUM_DEG) * deg_u;
}

pair<int, double> getBestBillboard_ByRatio(double B)
{
    int best_bb = -1;
    double best_inf = 0.0;
    double best_score = -1.0;
    double best_cost = 0.0;

    for (auto &bb : billboards)
    {
        double cost = C_BS(bb.id);
        if (cost <= 0.0 || cost > B)
            continue;

        unordered_set<int> S = {bb.id};
        double inf = calculateBillboardInfluence(S);
        if (inf <= 0.0)
            continue;

        double score = inf / cost;
        if (score > best_score)
        {
            best_score = score;
            best_bb = bb.id;
            best_inf = inf;
            best_cost = cost;
        }
    }

    cout << "[Best BB] ID = " << best_bb
         << ", Φ({b},∅) = " << best_inf
         << ", Cost = " << best_cost
         << ", Ratio = " << best_score << "\n";

    fout << "[Best BB] ID = " << best_bb
         << ", Φ({b},∅) = " << best_inf
         << ", Ratio = " << best_score << "\n";

    return {best_bb, best_inf};
}

pair<int, double> getBestSeed_ByRatio(double B)
{
    int best_seed = -1;
    double best_inf = 0.0;
    double best_score = -1.0;
    double best_cost = 0.0;

    for (int s : social_network_users)
    {
        double cost = C_G(s);
        if (cost <= 0.0 || cost > B)
            continue;

        unordered_set<int> N = {s};
        double inf = simulateIC_Trivalency(N);
        if (inf <= 0.0)
            continue;

        double score = inf / cost;
        if (score > best_score)
        {
            best_score = score;
            best_seed = s;
            best_inf = inf;
            best_cost = cost;
        }
    }

    cout << "[Best SN] ID = " << best_seed
         << ", Φ(∅,{s}) = " << best_inf
         << ", Cost = " << best_cost
         << ", Ratio = " << best_score << "\n";

    fout << "[Best SN] ID = " << best_seed
         << ", Φ(∅,{s}) = " << best_inf
         << ", Ratio = " << best_score << "\n";

    return {best_seed, best_inf};
}

double ComputeSeedCostStatistics()
{
    double total_cost = 0.0;
    int seed_count = 0;

    double min_cost = DBL_MAX;
    double max_cost = 0.0;

    for (int s : social_network_users)
    {
        double cost = C_G(s);
        if (cost == DBL_MAX)
            continue;

        total_cost += cost;
        seed_count++;

        if (cost != 0 && cost < min_cost)
            min_cost = cost;
        if (cost > max_cost)
            max_cost = cost;
    }

    double avg_cost = (seed_count > 0)
                          ? total_cost / seed_count
                          : 0.0;

    if (seed_count == 0)
    {
        fout << "No valid seed nodes found.\n";
        return 0.0;
    }

    fout << "Average Seed Cost  = " << avg_cost << "\n";
    cout << "Average Seed Cost  = " << avg_cost << "\n";
    return avg_cost;
}

double ComputeBillboardCostStatistics()
{
    double total_cost = 0.0;
    int billboard_count = 0;

    double min_cost = DBL_MAX;
    double max_cost = 0.0;

    for (auto &bb : billboards)
    {
        double cost = C_BS(bb.id);
        if (cost == DBL_MAX)
            continue;

        total_cost += cost;
        billboard_count++;

        if (cost < min_cost)
            min_cost = cost;
        if (cost > max_cost)
            max_cost = cost;
    }

    double avg_cost = (billboard_count > 0)
                          ? total_cost / billboard_count
                          : 0.0;

    if (billboard_count == 0)
    {
        fout << "No valid billboard slots found.\n";
        return 0.0;
    }

    fout << "Average Billboard Cost  = " << avg_cost << "\n";
    cout << "Average Billboard Cost  = " << avg_cost << "\n";
    return avg_cost;
}

void TwoPhaseGreedyInitialization(double &B_rem)
{
    cout << "\n===== TWO-PHASE GREEDY INITIALIZATION =====\n";
    fout << "\n===== TWO-PHASE GREEDY INITIALIZATION =====\n";

    vector<int> S; // selected billboards
    vector<int> N; // selected seeds
    vector<int> BS, VG;

    for (auto &bb : billboards)
        BS.push_back(bb.id);
    for (int u : social_network_users)
        VG.push_back(u);

    /* ---------- Best singleton candidates ---------- */

    pair<int, double> BB = getBestBillboard_ByRatio(B_rem);
    pair<int, double> SN = getBestSeed_ByRatio(B_rem);

    int b0 = BB.first;
    int s0 = SN.first;
    double phi_b = BB.second;
    double phi_s = SN.second;

    double cb = (b0 != -1) ? C_BS(b0) : DBL_MAX;
    double cs = (s0 != -1) ? C_G(s0) : DBL_MAX;

    cout << "Best Billboard singleton: ID = " << b0
         << ", Φ = " << phi_b
         << ", Cost = " << cb << "\n";
    cout << "Best Seed singleton: ID = " << s0
         << ", Φ = " << phi_s
         << ", Cost = " << cs << "\n";

    fout << "Best Billboard singleton: ID = " << b0
         << ", Φ = " << phi_b
         << ", Cost = " << cb << "\n";
    fout << "Best Seed singleton: ID = " << s0
         << ", Φ = " << phi_s
         << ", Cost = " << cs << "\n";

    bool bb_selected = false, sn_selected = false;

    /* ---------- Joint feasibility ---------- */

    if (b0 != -1 && s0 != -1 && cb + cs <= B_rem)
    {
        cout << "SELECTED → BOTH | BILLBOARD = " << b0
             << " , SEED = " << s0 << "\n";
        fout << "SELECTED → BOTH | BILLBOARD = " << b0
             << " , SEED = " << s0 << "\n";

        S.push_back(b0);
        N.push_back(s0);
        B_rem -= (cb + cs);

        bb_selected = true;
        sn_selected = true;
    }
    else
    {
        cout << "Joint selection infeasible → selecting best alone\n";
        fout << "Joint selection infeasible → selecting best alone\n";

        double bb_score = (b0 != -1 && cb <= B_rem) ? (phi_b / cb) : -1e18;
        double sn_score = (s0 != -1 && cs <= B_rem) ? (phi_s / cs) : -1e18;

        if (bb_score >= sn_score && b0 != -1 && cb <= B_rem)
        {
            S.push_back(b0);
            B_rem -= cb;
            bb_selected = true;

            cout << "SELECTED → BILLBOARD " << b0 << "\n";
            fout << "SELECTED → BILLBOARD " << b0 << "\n";
        }
        else if (s0 != -1 && cs <= B_rem)
        {
            N.push_back(s0);
            B_rem -= cs;
            sn_selected = true;

            cout << "SELECTED → SEED " << s0 << "\n";
            fout << "SELECTED → SEED " << s0 << "\n";
        }
        else
        {
            cout << "No feasible singleton selected\n";
            fout << "No feasible singleton selected\n";
        }
    }

    if (b0 != -1)
        BS.erase(remove(BS.begin(), BS.end(), b0), BS.end());
    if (s0 != -1)
        VG.erase(remove(VG.begin(), VG.end(), s0), VG.end());

    cout << "Remaining Budget after initialization = " << B_rem << "\n";
    fout << "Remaining Budget after initialization = " << B_rem << "\n";

    /* ---------- Priority Queue Phase ---------- */

    priority_queue<PQItem, vector<PQItem>, PQCompare> pq;

    unordered_set<int> S0(S.begin(), S.end());
    unordered_set<int> N0(N.begin(), N.end());

    double AVG_SEED_COST = ComputeSeedCostStatistics();
    double AVG_BB_COST = ComputeBillboardCostStatistics();

    double Phi_base = calculateTotalInfluence(S0, N0);
    int i = 0, j = 0;
    for (int b : BS)
    {
        cout << "BB " << i++ << "\n";
        double cost = C_BS(b);
        if (cost <= 0.0 || cost > B_rem)
            continue;

        unordered_set<int> Sb = S0;
        Sb.insert(b);

        double delta = calculateTotalInfluence(Sb, N0) - Phi_base;
        if (delta > 0.0)
            pq.push({b, delta / AVG_BB_COST, false});
    }

    for (int s : VG)
    {
        cout << "SN " << j++ << "\n";
        double cost = C_G(s);
        if (cost <= 0.0 || cost > B_rem)
            continue;

        unordered_set<int> Ns = N0;
        Ns.insert(s);

        double delta = calculateTotalInfluence(S0, Ns) - Phi_base;
        if (delta > 0.0)
            pq.push({s, delta / AVG_SEED_COST, true});
    }

    cout << "Step-1 Combined PQ size = " << pq.size() << "\n";
    fout << "Step-1 Combined PQ size = " << pq.size() << "\n";

    /* ---------- Main loop ---------- */

    while (B_rem > 0 && !pq.empty())
    {
        PQItem e = pq.top();
        pq.pop();

        unordered_set<int> S_cur(S.begin(), S.end());
        unordered_set<int> N_cur(N.begin(), N.end());

        double Phi_cur = calculateTotalInfluence(S_cur, N_cur);

        double delta_true = 0.0;
        double cost = 0.0;
        double new_key = 0.0;

        if (e.isSeed)
        {
            cost = C_G(e.id);
            if (cost <= 0.0 || cost > B_rem)
                continue;

            N_cur.insert(e.id);
            delta_true = calculateTotalInfluence(S_cur, N_cur) - Phi_cur;
            if (delta_true <= 0.0)
                continue;

            new_key = delta_true / AVG_SEED_COST;
        }
        else
        {
            cost = C_BS(e.id);
            if (cost <= 0.0 || cost > B_rem)
                continue;

            S_cur.insert(e.id);
            delta_true = calculateTotalInfluence(S_cur, N_cur) - Phi_cur;
            if (delta_true <= 0.0)
                continue;

            new_key = delta_true / AVG_BB_COST;
        }

        if (pq.empty() || new_key >= pq.top().score)
        {
            if (e.isSeed)
            {
                N.push_back(e.id);
                VG.erase(remove(VG.begin(), VG.end(), e.id), VG.end());

                cout << "SELECTED → SEED " << e.id
                     << " | Cost = " << cost << "\n";
                fout << "SELECTED → SEED " << e.id
                     << " | Cost = " << cost << "\n";
            }
            else
            {
                S.push_back(e.id);
                BS.erase(remove(BS.begin(), BS.end(), e.id), BS.end());

                cout << "SELECTED → BILLBOARD " << e.id
                     << " | Cost = " << cost << "\n";
                fout << "SELECTED → BILLBOARD " << e.id
                     << " | Cost = " << cost << "\n";
            }

            B_rem -= cost;

            cout << "Remaining Budget = " << B_rem << "\n";
            fout << "Remaining Budget = " << B_rem << "\n";
        }
        else
        {
            e.score = new_key;
            pq.push(e);
        }
    }

    /* ================= FINAL SUMMARY ================= */

    double bb_cost = 0.0, seed_cost = 0.0;
    for (int b : S)
        bb_cost += C_BS(b);
    for (int s : N)
        seed_cost += C_G(s);

    double bb_inf = calculateBillboardInfluence(
        unordered_set<int>(S.begin(), S.end()));
    double seed_inf = simulateIC_Trivalency(
        unordered_set<int>(N.begin(), N.end()));

    cout << "\n===== FINAL SUMMARY (Two-Phase Init) =====\n";
    fout << "\n===== FINAL SUMMARY (Two-Phase Init) =====\n";

    cout << "Number of Billboards allocated: " << S.size() << "\n";
    cout << "Number of Seed nodes allocated: " << N.size() << "\n";
    fout << "Number of Billboards allocated: " << S.size() << "\n";
    fout << "Number of Seed nodes allocated: " << N.size() << "\n";

    cout << "Influence from Billboards: " << bb_inf << "\n";
    cout << "Influence from Seeds: " << seed_inf << "\n";
    fout << "Influence from Billboards: " << bb_inf << "\n";
    fout << "Influence from Seeds: " << seed_inf << "\n";

    cout << "Billboard cost: " << bb_cost << "\n";
    cout << "Seed cost: " << seed_cost << "\n";
    fout << "Billboard cost: " << bb_cost << "\n";
    fout << "Seed cost: " << seed_cost << "\n";

    cout << "Total Influence = "
         << calculateTotalInfluence(
                unordered_set<int>(S.begin(), S.end()),
                unordered_set<int>(N.begin(), N.end()))
         << "\n";

    fout << "Total Influence = "
         << calculateTotalInfluence(
                unordered_set<int>(S.begin(), S.end()),
                unordered_set<int>(N.begin(), N.end()))
         << "\n";
}

int main()
{
    // double AVG_SEED_COST = ComputeSeedCostStatistics();
    // double AVG_BB_COST = ComputeBillboardCostStatistics();
    auto start = chrono::high_resolution_clock::now();
    fout.open("resultTwoPhaseTrivalencyBudget1500.txt", ios::out | ios::app);
    // 🔹 1. Load social network (seed nodes)
    loadSocialNetworkData("SN_Trivalancy_USA.csv");
    // ↑ put the correct path if needed

    // 🔹 2. Load billboards (uses B_Cost1)
    loadBillboardData("Final_BB.csv");

    loadUserBillboardInfluence("new_ub_US.csv");

    // 🔹 3. Run Algorithm 1 for ONE advertiser
    double B = 1500;
    TwoPhaseGreedyInitialization(B);

    auto end = chrono::high_resolution_clock::now();
    chrono::duration<double> duration = end - start;

    cout << "\nTotal execution time: " << duration.count() << " seconds\n";
    fout << "\nTotal execution time: " << duration.count() << " seconds\n";

    fout.flush();
    fout.close();

    return 0;
}

