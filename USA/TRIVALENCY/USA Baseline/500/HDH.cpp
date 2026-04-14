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
unordered_map<int, vector<pair<int, double>>> social_graph_prob;

// Separate billboard users from social network users
unordered_set<int> billboard_users; // Users influenced by billboards (51K+)
unordered_map<int, int> node_degrees;

extern vector<Billboard> billboards;
extern unordered_set<int> social_network_users;

unordered_map<int, double> bbInf;
unordered_map<int, double> bbCost;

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

    while (getline(file, line))
    {
        if (line.empty())
            continue;

        stringstream ss(line);
        vector<string> cols;
        string cell;

        while (getline(ss, cell, ','))
            cols.push_back(cell);

        // Need at least up to num_influence (index 11)
        if (cols.size() < 12)
        {
            cerr << "Skipping malformed billboard row\n";
            continue;
        }

        try
        {
            Billboard bb;

            // 🔴 Billboard ID = B_index
            bb.id = stoi(cols[11]);                // B_index

            // 🔴 Number of influence (for HDH sorting)
            bb.num_influence = stoi(cols[10]);    // as requested

            // 🔴 Billboard cost
            bb.cost = stod(cols[9]);             // B_Cost

            billboards.push_back(bb);
        }
        catch (...)
        {
            cerr << "Failed parsing billboard row\n";
            continue;
        }
    }

    file.close();

    fout << "Loaded billboard data\n";
    fout << "Total billboard slots: " << billboards.size() << "\n";
    fout << "Billboard ID = B_index column\n";
}


void loadSocialNetworkData(const string &filename)
{
    auto data = parseCSV(filename);

    social_graph.clear();      // optional legacy
    social_graph_prob.clear(); // MAIN graph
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
                double p = stod(row[2]); // 🔴 USE AS-IS

                // (Optional safety only)
                if (p < 0.0)
                    p = 0.0;
                if (p > 1.0)
                    p = 1.0;

                social_graph_prob[u].push_back({v, p});

                social_network_users.insert(u);
                social_network_users.insert(v);

                node_degrees[u]++; // OUT-degree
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

        if (mapStr.find("set()") != string::npos)
            continue;

        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '"'), mapStr.end());
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '{'), mapStr.end());
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '}'), mapStr.end());

        stringstream mapSS(mapStr);
        string pairStr;

        while (getline(mapSS, pairStr, ','))
        {
            stringstream pairSS(pairStr);
            string bbIndexStr, probStr;

            if (!getline(pairSS, bbIndexStr, ':'))
                continue;
            if (!getline(pairSS, probStr))
                continue;

            try
            {
                // 🔴 Billboard ID = B_index
                int billboard_id = stoi(bbIndexStr);
                double prob = stod(probStr);

                if (prob < 0.0) prob = 0.0;
                if (prob > 1.0) prob = 1.0;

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
         << " users (Billboard ID = B_index)\n";
}


// Calculate billboard influence using independent exposure model
double calculateBillboardInfluence(const unordered_set<int> &billboard_slots)
{
    if (billboard_slots.empty())
        return 0.0;

    double total_influence = 0.0;

    // For each user, calculate probability of being influenced by at least one billboard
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

                // Early exit: already fully influenced
                if (prob_not_influenced <= 1e-12)
                    break;
            }
        }

        total_influence += (1.0 - prob_not_influenced);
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
                double prob = edge.second; // 🔴 dataset probability (AS-IS)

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
                double prob = edge.second; // 🔴 dataset probability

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


double SeedOnlyInfluence(int s)
{
    return simulateIC_Trivalency({s});
}

/* ===================== COST FUNCTIONS ===================== */

void storeInf(int &BB){
    bbInf[BB] = calculateBillboardInfluence({BB}); 
}

double C_BS(int bb)
{
    uniform_real_distribution<double> dist1(0.9, 1.1);
    uniform_real_distribution<double> dist2(1.1, 1.5);

    double a = dist1(rng);
    double b = dist2(rng);
    return a * b * bbInf[bb];
}

void storeCost(int BB){
    bbCost[BB] = C_BS(BB);
}

double C_G(int s)
{
    if (!node_degrees.count(s) || SUM_DEG == 0)
        return DBL_MAX;

    return ((double) 2.0 * social_network_users.size() / SUM_DEG) * node_degrees[s];
}

/* ===================== HDH ALLOCATION ===================== */

void HDH_Allocation(double B)
{

    double B_rem = B;
    int step = 1;

    vector<int> seeds(social_network_users.begin(),
                      social_network_users.end());

    vector<Billboard> boards = billboards;
    for(auto it : billboards){
        storeInf(it.id);
        storeCost(it.id);
    }

    sort(seeds.begin(), seeds.end(),
         [&](int a, int b)
         {
             return node_degrees[a] > node_degrees[b];
         });

    sort(boards.begin(), boards.end(),
         [&](const Billboard &a, const Billboard &b)
         {
             return a.num_influence > b.num_influence;
         });

    unordered_set<int> S, N;

    cout << "\n===== HDH ALLOCATION START =====\n";
    fout << "\n===== HDH ALLOCATION START =====\n";

    cout << "Initial Budget = " << B_rem << endl;
    fout << "Initial Budget = " << B_rem << endl;

    while (B_rem > 1 && (!seeds.empty() || !boards.empty()))
    {
        cout << "\n--- STEP " << step++ << " ---\n";

        int s = seeds.empty() ? -1 : seeds.front();
        int b = boards.empty() ? -1 : boards.front().id;

        double s_inf = (s != -1) ? SeedOnlyInfluence(s) : -1;
        double b_inf = (b != -1) ? bbInf[b] : -1;

        double s_cost = (s != -1) ? C_G(s) : DBL_MAX;
        double b_cost = (b != -1) ? bbCost[b] : DBL_MAX;

        cout << "Best Seed Candidate: ";
        if (s != -1)
        {
            cout << s << " | Influence = " << s_inf << " | Cost = " << s_cost << endl;
            fout << s << " | Influence = " << s_inf << " | Cost = " << s_cost << endl;
        }
        else
        {
            cout << "NONE\n";
            fout << "NONE\n";
        }

        cout << "Best Billboard Candidate: ";
        if (b != -1)
        {
            cout << b << " | Influence = " << b_inf << " | Cost = " << b_cost << endl;
            fout << b << " | Influence = " << b_inf << " | Cost = " << b_cost << endl;
        }
        else
        {
            cout << "NONE\n";
            fout << "NONE\n";
        }

        bool allocated = false;

        if (b_inf/b_cost >= s_inf/s_cost)
        {
            if (b != -1 && b_cost <= B_rem && b_cost > 0)
            {
                cout << "→ Allocated BILLBOARD " << b << endl;
                fout << "→ Allocated BILLBOARD " << b << endl;
                S.insert(b);
                B_rem -= b_cost;
                allocated = true;
            }
            else if (s != -1 && s_cost <= B_rem && s_cost > 0)
            {
                cout << "→ Allocated SEED " << s << endl;
                fout << "→ Allocated SEED " << s << endl;
                N.insert(s);
                B_rem -= s_cost;
                allocated = true;
            }
        }
        else
        {
            if (s != -1 && s_cost <= B_rem && s_cost > 0)
            {
                cout << "→ Allocated SEED " << s << endl;
                fout << "→ Allocated SEED " << s << endl;
                N.insert(s);
                B_rem -= s_cost;
                allocated = true;
            }
            else if (b != -1 && b_cost <= B_rem && b_cost > 0)
            {
                cout << "→ Allocated BILLBOARD " << b << endl;
                fout << "→ Allocated BILLBOARD " << b << endl;
                S.insert(b);
                B_rem -= b_cost;
                allocated = true;
            }
        }

        if (!seeds.empty())
            seeds.erase(seeds.begin());
        if (!boards.empty())
            boards.erase(boards.begin());

        cout << "Remaining Budget = " << B_rem << endl;
        fout << "Remaining Budget = " << B_rem << endl;
    }

    /* ================= FINAL SUMMARY ================= */

    double bb_cost = 0.0, seed_cost = 0.0;
    for (int b : S)
        bb_cost += bbCost[b];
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

/* ===================== MAIN ===================== */

int main()
{
    auto start = chrono::high_resolution_clock::now();
    fout.open("resultHDH_Budget=2000.txt", ios::out | ios::app);
     // 🔹 1. Load social network (seed nodes)
    loadSocialNetworkData("SN_Trivalancy_USA.csv");
    // ↑ put the correct path if needed

    // 🔹 2. Load billboards (uses B_Cost1)
    loadBillboardData("Final_BB.csv");

    loadUserBillboardInfluence("new_ub_US.csv");

    double Budget = 2000;
    HDH_Allocation(Budget);

    auto end = chrono::high_resolution_clock::now();
    chrono::duration<double> duration = end - start;

    cout << "\nTotal execution time: " << duration.count() << " seconds\n";
    fout << "\nTotal execution time: " << duration.count() << " seconds\n";

    fout.flush();
    fout.close();
}