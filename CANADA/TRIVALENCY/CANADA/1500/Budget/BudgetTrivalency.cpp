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

// Set of all social network users (V)
unordered_set<int> social_network_users;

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

// Global data structures
vector<Billboard> billboards;
vector<Advertiser> advertisers;
unordered_map<int, vector<int>> social_graph; // Directed IC graph: u -> v
unordered_map<int, unordered_map<int, double>> user_billboard_influence;
// Directed IC graph with dataset probabilities
unordered_map<int, vector<pair<int,double>>> social_graph_prob;


// Separate billboard users from social network users
unordered_set<int> billboard_users;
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

// UNIFORM MODEL FOR INFLUENCE OF SOCIAL NETWORK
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

    return  billboard_inf + social_inf + interaction;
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

int computeK_Billboards_TopK(double B)
{
    struct BBItem
    {
        int id;
        double influence;
        double cost;
        double score;
    };

    vector<BBItem> bbList;

    for (auto &bb : billboards)
    {
        double cost = C_BS(bb.id);
        if (cost <= 0.0)
            continue;

        // Singleton billboard influence
        unordered_set<int> S = {bb.id};
        double inf = calculateBillboardInfluence(S);

        if (inf <= 0.0)
            continue;

        bbList.push_back({bb.id, inf, cost, inf / cost});
    }

    // Sort by influence / cost (descending)
    sort(bbList.begin(), bbList.end(),
         [](const BBItem &a, const BBItem &b)
         {
             return a.score > b.score;
         });

    double B_rem = B;
    int count = 0;

    for (auto &bb : bbList)
    {
        if (bb.cost <= B_rem)
        {
            B_rem -= bb.cost;
            count++;
        }
        else
        {
            break;
        }
    }
    cout << "K_BB = " << count << "\n";
    fout << "K_BB = " << count << "\n";
    return count;
}

int computeK_Seeds_TopK(double B)
{
    struct SeedItem
    {
        int id;
        double influence;
        double cost;
        double score;
    };

    vector<SeedItem> seedList;

    for (int s : social_network_users)
    {
        double cost = C_G(s);
        if (cost <= 0.0)
            continue;

        // Singleton seed influence
        unordered_set<int> N = {s};
        double inf = simulateIC_Trivalency(N);

        if (inf <= 0.0)
            continue;

        seedList.push_back({s, inf, cost, inf / cost});
    }

    // Sort by influence / cost (descending)
    sort(seedList.begin(), seedList.end(),
         [](const SeedItem &a, const SeedItem &b)
         {
             return a.score > b.score;
         });

    double B_rem = B;
    int count = 0;

    for (auto &sd : seedList)
    {
        if (sd.cost <= B_rem)
        {
            B_rem -= sd.cost;
            count++;
        }
        else
        {
            break;
        }
    }
    cout << "K_SN = " << count << "\n";
    fout << "K_SN = " << count << "\n";
    return count;
}

int computeK_TopK(double B)
{
    int k_bb = computeK_Billboards_TopK(B);
    int k_sn = computeK_Seeds_TopK(B);

    int k = min(k_bb, k_sn);
    k = max(k, 1); // safety

    cout << "[Top-K] k_bb = " << k_bb
         << ", k_sn = " << k_sn
         << ", FINAL k = " << k << "\n";
    fout << "[Top-K] k_bb = " << k_bb
         << ", k_sn = " << k_sn
         << ", FINAL k = " << k << "\n";

    return k;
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

/* GREEDY ALGORITHM  */
void GreedyNonBisubmodular(double B)
{
    vector<int> S; // selected billboards
    vector<int> N; // selected seeds

    int k = computeK_TopK(B);
    k = max(k, 1); // safety
    cout << "Final k = " << k << "\n";
    fout << "Final k = " << k << "\n";

    double B_rem = B;
    int iter = 1;

    vector<int> BS, VG;
    for (auto &bb : billboards)
        BS.push_back(bb.id);

    for (int u : social_network_users)
        VG.push_back(u);

    const double EPSILON = 0.5;
    double AVG_SEED_COST = ComputeSeedCostStatistics();
    double AVG_BB_COST = ComputeBillboardCostStatistics();

    while (B_rem > 0 && (!BS.empty() || !VG.empty()))
    {
        cout << "\n================ ITERATION " << iter << " =================\n";
        fout << "\n================ ITERATION " << iter << " =================\n";
        cout << "Remaining Budget = " << B_rem << "\n";
        fout << "Remaining Budget = " << B_rem << "\n";
        iter++;

        double best_billboard_gain = -1e18;
        double best_seed_gain = -1e18;

        double best_billboard_delta = 0.0;
        double best_seed_delta = 0.0;

        int b_star = -1;
        int s_star = -1;

        double Phi_SN = Phi(S, N);

        int bs_n = BS.size();
        int vg_n = VG.size();

        int bs_sample_size =
            min(bs_n, (int)ceil((double)((bs_n / k) * log(1.0 / EPSILON))));
        int vg_sample_size =
            min(vg_n, (int)ceil((double)((vg_n / k) * log(1.0 / EPSILON))));

        cout << "BB sample size = " << bs_sample_size << "\n";
        cout << "SN sample size = " << vg_sample_size << "\n";
        fout << "BB sample size = " << bs_sample_size << "\n";
        fout << "SN sample size = " << vg_sample_size << "\n";

        vector<int> BS_sample = BS;
        vector<int> VG_sample = VG;

        shuffle(BS_sample.begin(), BS_sample.end(), rng);
        shuffle(VG_sample.begin(), VG_sample.end(), rng);

        BS_sample.resize(bs_sample_size);
        VG_sample.resize(vg_sample_size);

        for (int b : BS_sample)
        {
            if (find(S.begin(), S.end(), b) != S.end())
                continue;

            double cost = C_BS(b);
            if (cost <= 0)
                continue;

            vector<int> S_plus = S;
            S_plus.push_back(b);

            double delta = Phi(S_plus, N) - Phi_SN;
            double gain = (delta / cost);

            if (gain > best_billboard_gain)
            {
                best_billboard_gain = gain;
                best_billboard_delta = delta;
                b_star = b;
            }
        }

        for (int s : VG_sample)
        {
            if (find(N.begin(), N.end(), s) != N.end())
                continue;

            double cost = C_G(s);
            if (cost <= 0)
                continue;

            vector<int> N_plus = N;
            N_plus.push_back(s);

            double delta = Phi(S, N_plus) - Phi_SN;
            double gain = (delta / cost);

            if (gain > best_seed_gain)
            {
                best_seed_gain = gain;
                best_seed_delta = delta;
                s_star = s;
            }
        }

        cout << "\nBest Billboard Candidate:\n";
        fout << "\nBest Billboard Candidate:\n";
        if (b_star != -1)
        {
            cout << "  ID = " << b_star
                 << ", ΔΦ = " << best_billboard_delta
                 << ", Marginal Gain = " << best_billboard_gain
                 << ", Cost = " << C_BS(b_star) << "\n";
            fout << "  ID = " << b_star
                 << ", ΔΦ = " << best_billboard_delta
                 << ", Marginal Gain = " << best_billboard_gain
                 << ", Cost = " << C_BS(b_star) << "\n";
        }

        cout << "Best Seed Candidate:\n";
        fout << "Best Seed Candidate:\n";
        if (s_star != -1)
        {
            cout << "  ID = " << s_star
                 << ", ΔΦ = " << best_seed_delta
                 << ", Marginal Gain = " << best_seed_gain
                 << ", Cost = " << C_G(s_star) << "\n";
            fout << "  ID = " << s_star
                 << ", ΔΦ = " << best_seed_delta
                 << ", Marginal Gain = " << best_seed_gain
                 << ", Cost = " << C_G(s_star) << "\n";
        }

        double b_ratio = -1e18, s_ratio = -1e18;
        if (b_star != -1)
            b_ratio = best_billboard_delta / AVG_BB_COST;
        if (s_star != -1)
            s_ratio = best_seed_delta / AVG_SEED_COST;

        bool allocated = false;

        if (b_star != -1 && b_ratio >= s_ratio && C_BS(b_star) <= B_rem)
        {
            cout << "\nSELECTED → BILLBOARD " << b_star << "\n";
            fout << "\nSELECTED → BILLBOARD " << b_star << "\n";
            S.push_back(b_star);
            B_rem -= C_BS(b_star);
            BS.erase(remove(BS.begin(), BS.end(), b_star), BS.end());
            allocated = true;
        }
        else if (s_star != -1 && C_G(s_star) <= B_rem)
        {
            cout << "\nSELECTED → SEED " << s_star << "\n";
            fout << "\nSELECTED → SEED " << s_star << "\n";
            N.push_back(s_star);
            B_rem -= C_G(s_star);
            VG.erase(remove(VG.begin(), VG.end(), s_star), VG.end());
            allocated = true;
        }

        if (!allocated)
        {
            if (b_star != -1)
                BS.erase(remove(BS.begin(), BS.end(), b_star), BS.end());
            if (s_star != -1)
                VG.erase(remove(VG.begin(), VG.end(), s_star), VG.end());

            cout << "\nSkipping infeasible candidates and continuing search.\n";
            fout << "\nSkipping infeasible candidates and continuing search.\n";
        }

        cout << "Budget after iteration = " << B_rem << "\n";
        fout << "Budget after iteration = " << B_rem << "\n";
    }

    /* ================= FINAL REPORT ================= */

    double bb_cost = 0.0, seed_cost = 0.0;
    for (int b : S)
        bb_cost += C_BS(b);
    for (int s : N)
        seed_cost += C_G(s);

    double bb_inf = calculateBillboardInfluence(unordered_set<int>(S.begin(), S.end()));
    double seed_inf = simulateIC_Trivalency(unordered_set<int>(N.begin(), N.end()));

    double bb_pct = (bb_cost / B) * 100.0;
    double seed_pct = (seed_cost / B) * 100.0;

    cout << "\n===== FINAL SUMMARY =====\n";
    fout << "\n===== FINAL SUMMARY =====\n";

    cout << "Number of Billboards allocated: " << S.size() << "\n";
    cout << "Number of Seed nodes allocated: " << N.size() << "\n";
    fout << "Number of Billboards allocated: " << S.size() << "\n";
    fout << "Number of Seed nodes allocated: " << N.size() << "\n";

    cout << "Influence from Billboards: " << bb_inf << "\n";
    cout << "Influence from Seeds: " << seed_inf << "\n";
    fout << "Influence from Billboards: " << bb_inf << "\n";
    fout << "Influence from Seeds: " << seed_inf << "\n";

    cout << "Billboard cost: " << bb_cost << " (" << bb_pct << "%)\n";
    cout << "Seed cost: " << seed_cost << " (" << seed_pct << "%)\n";
    fout << "Billboard cost: " << bb_cost << " (" << bb_pct << "%)\n";
    fout << "Seed cost: " << seed_cost << " (" << seed_pct << "%)\n";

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

/* MAIN */

int main()
{
    auto start = chrono::high_resolution_clock::now();
    fout.open("resultsBudgetTrivalencyBudget1500txt", ios::out | ios::app);
    // 🔹 1. Load social network (seed nodes)
    loadSocialNetworkData("SN_Trivalancy_USA.csv");
    // ↑ put the correct path if needed

    // 🔹 2. Load billboards (uses B_Cost1)
    loadBillboardData("Final_BB.csv");

    loadUserBillboardInfluence("new_ub_US.csv");

    // 🔹 3. Run Algorithm 1 for ONE advertiser
    double B = 1500;
    GreedyNonBisubmodular(B);

    auto end = chrono::high_resolution_clock::now();
    chrono::duration<double> duration = end - start;

    cout << "\nTotal execution time: " << duration.count() << " seconds\n";
    fout << "\nTotal execution time: " << duration.count() << " seconds\n";

    fout.flush();
    fout.close();

    return 0;
}

