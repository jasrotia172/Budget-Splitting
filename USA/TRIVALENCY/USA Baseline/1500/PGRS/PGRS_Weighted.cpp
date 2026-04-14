#include <iostream>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <queue>
#include <random>
#include <cfloat>
#include<fstream>
#include<chrono>
using namespace std;

static mt19937 rng(random_device{}());
fstream fout;

/* ===================== DATA STRUCTURES ===================== */

struct Billboard
{
    int id;
    double latitude;
    double longitude;
    string start_time;
    string end_time;
    double influence;
    int num_influence;   // impressions
    double cost;
};

vector<Billboard> billboards;
unordered_map<int, vector<int>> social_graph;
unordered_set<int> social_network_users;
unordered_map<int, int> node_degrees;
unordered_map<int, unordered_map<int, double>> user_billboard_influence;
unordered_map<int, vector<pair<int,double>>> social_graph_prob;

unordered_map<int, double> bbInf;
unordered_map<int, double> bbCost;


double SUM_DEG = 0.0;

/* ===================== CSV PARSER ===================== */

vector<vector<string>> parseCSV(const string &filename)
{
    vector<vector<string>> data;
    ifstream file(filename);
    string line;
    getline(file, line);

    while (getline(file, line))
    {
        vector<string> row;
        string cell;
        stringstream ss(line);
        while (getline(ss, cell, ','))
            row.push_back(cell);
        data.push_back(row);
    }
    return data;
}

/* ===================== LOAD BILLBOARDS ===================== */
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
                social_graph[u].push_back(v);   // ADD THIS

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

double calculateBillboardInfluence(const unordered_set<int> &billboard_slots)
{
    if (billboard_slots.empty())
        return 0.0;

    double total_influence = 0.0;

    // For each user, compute probability of exposure from at least one billboard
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

                // Early stop if already saturated
                if (prob_not_influenced <= 1e-12)
                    break;
            }
        }

        total_influence += (1.0 - prob_not_influenced);
    }

    return total_influence;
}

// Trivalency MODEL FOR INFLUENCE OF SOCIAL NETWORK
double simulateIC_Weighted(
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
    double social_inf = simulateIC_Weighted(seed_nodes);
    double interaction = calculateInteractionEffect(billboard_slots, seed_nodes);

    return billboard_inf + social_inf + interaction;
}

double BillboardOnlyInfluence(int b)
{
    return calculateBillboardInfluence({b});
}

double SeedOnlyInfluence(int s)
{
    return simulateIC_Weighted({s});
}

/* ===================== COST FUNCTIONS ===================== */



double C_BS(int bb)
{
    uniform_real_distribution<double> dist1(0.9, 1.1);
    uniform_real_distribution<double> dist2(1.1, 1.5);

    double a = dist1(rng);
    double b = dist2(rng);
    return a * b * bbInf[bb];

}
void storeInf(int &BB){
    bbInf[BB] = calculateBillboardInfluence({BB}); 
    bbCost[BB]=C_BS(BB);
}
double C_G(int s)
{
    if (!node_degrees.count(s) || SUM_DEG == 0)
    return DBL_MAX;

    return (4.0*(double) social_network_users.size() / SUM_DEG) * node_degrees[s];
}


//PGRS 
unordered_map<int, double> ComputePageRank(int max_iter = 100, double damping = 0.85)
{
    unordered_map<int, double> pr, new_pr;

    int N = social_network_users.size();
    if (N == 0) return pr;

    double init = 1.0 / N;
    for (int u : social_network_users)
        pr[u] = init;

    for (int iter = 0; iter < max_iter; iter++)
    {
        new_pr.clear();

        for (int u : social_network_users)
            new_pr[u] = (1.0 - damping) / N;

        double dangling_sum = 0.0;

        for (auto &p : social_graph)
        {
            int u = p.first;
            if (node_degrees[u] == 0)
            {
                dangling_sum += pr[u];
                continue;
            }

            double share = damping * pr[u] / node_degrees[u];
            for (int v : p.second)
                new_pr[v] += share;
        }

        double dangling_share = damping * dangling_sum / N;
        for (int u : social_network_users)
            new_pr[u] += dangling_share;

        pr.swap(new_pr);
    }

    return pr;
}


void PGRS_Allocation(double B)
{
    for(auto it : billboards){
        storeInf(it.id);
    }
    double BB_COST = 0;
    double SN_COST = 0;
    double B_rem = B;
    int step = 1;

    // compute PageRank once
    auto pagerank = ComputePageRank();

    vector<int> seeds(social_network_users.begin(),
                      social_network_users.end());

    vector<Billboard> boards = billboards;

    // sort seeds by PageRank (descending)
    sort(seeds.begin(), seeds.end(),
         [&](int a, int b)
         {
             return pagerank[a] > pagerank[b];
         });

    // sort billboards by impressions
    sort(boards.begin(), boards.end(),
         [&](const Billboard &a, const Billboard &b)
         {
             return a.num_influence > b.num_influence;
         });

    unordered_set<int> S, N;

    cout << "\n===== PGRS ALLOCATION START =====\n";
    cout << "Initial Budget = " << B_rem << endl;

    while (B_rem > 1 && (!seeds.empty() || !boards.empty()))
    {
        cout << "\n--- STEP " << step++ << " ---\n";

        int s = seeds.empty() ? -1 : seeds.front();
        int b = boards.empty() ? -1 : boards.front().id;

        double s_inf = (s != -1) ? SeedOnlyInfluence(s) : -1;
        double b_inf = (b != -1) ? BillboardOnlyInfluence(b) : -1;

        double s_cost = (s != -1) ? C_G(s) : DBL_MAX;
        double b_cost = (b != -1) ? bbCost[b] : DBL_MAX;

        cout << "Best PageRank Seed: ";
        if (s != -1 && s_cost>0.0)
            cout << s << " | PR=" << pagerank[s]
                 << " | Influence=" << s_inf
                 << " | Cost=" << s_cost << endl;
        else
            cout << "NONE\n";

        cout << "Best Billboard Candidate: ";
        if (b != -1 && b_cost>0.0)
            cout << b << " | Influence=" << b_inf
                 << " | Cost=" << b_cost << endl;
        else
            cout << "NONE\n";

        bool allocated = false;

        if (b_inf/b_cost>= s_inf/s_cost)
        {
            if (b != -1 && b_cost>0.0 && b_cost <= B_rem)
            {
                cout << "→ Allocated BILLBOARD " << b << endl;
                S.insert(b);
                B_rem -= b_cost;
                allocated = true;
                BB_COST += b_cost;
            }
            else if (s != -1 && s_cost > 0.0 && s_cost <= B_rem)
            {
                cout << "→ Allocated SEED " << s << endl;
                N.insert(s);
                B_rem -= s_cost;
                allocated = true;
                SN_COST += s_cost;
            }
        }
        else
        {
            if (s != -1 && s_cost > 0.0 && s_cost <= B_rem)
            {
                cout << "→ Allocated SEED " << s << endl;
                N.insert(s);
                B_rem -= s_cost;
                allocated = true;
                SN_COST += s_cost;
            }
            else if (b != -1 && b_cost>0.0 && b_cost <= B_rem)
            {
                cout << "→ Allocated BILLBOARD " << b << endl;
                S.insert(b);
                B_rem -= b_cost;
                allocated = true;
                BB_COST += b_cost;
            }
        }

        // ALWAYS consume candidates
        if (!seeds.empty()) seeds.erase(seeds.begin());
        if (!boards.empty()) boards.erase(boards.begin());

        if (!allocated)
        {
            cout << "→ No feasible allocation. Candidates discarded.\n";
        }

        cout << "Remaining Budget = " << B_rem << endl;
    }

    /* ================= FINAL SUMMARY ================= */

    cout << "\n===== PGRS FINAL RESULT =====\n";
    cout << "Remaining Budget = " << B_rem << endl;



    cout << "No. of Seed nodes : " << N.size() << endl;
    cout << "No. of Billboard slots allocated : " << S.size() << endl;

    cout << "Influence due to Billboards : "
         << calculateBillboardInfluence(S) << endl;

    cout << "Influence due to Seed Nodes : "
         << simulateIC_Weighted(N) << endl;

    cout << "Total Influence : "
         << calculateTotalInfluence(S, N) << endl;

    cout << "\n===== PGRS FINAL RESULT =====\n";
    cout << "Remaining Budget = " << B_rem << endl;

    cout << "Budget allocated to BB : " << BB_COST << endl;
    cout << "Budget allocated to SN : " << SN_COST << endl;

    fout << "Budget allocated to BB : " << BB_COST << endl;
    fout << "Budget allocated to SN : " << SN_COST << endl;

    fout << "No. of Seed nodes : " << N.size() << endl;
    fout << "No. of Billboard slots allocated : " << S.size() << endl;

    fout << "Influence due to Billboards : "
         << calculateBillboardInfluence(S) << endl;

    fout << "Influence due to Seed Nodes : "
         << simulateIC_Weighted(N) << endl;

    fout << "Total Influence : "
         << calculateTotalInfluence(S, N) << endl;
}



/* ===================== MAIN ===================== */

int main()
{
    auto start = chrono::high_resolution_clock::now();
    fout.open("resultPGRS_budget=1500.txt", ios::out | ios::app);

 loadSocialNetworkData("SN_Trivalancy_USA.csv");
    loadBillboardData("Final_BB.csv");
    loadUserBillboardInfluence("new_ub_US.csv");

    double Budget = 1500;
    PGRS_Allocation(Budget);
    

    auto end = chrono::high_resolution_clock::now();
    chrono::duration<double> duration = end - start;

    cout << "\nTotal execution time: " << duration.count() << " seconds\n";
    fout << "\nTotal execution time: " << duration.count() << " seconds\n";

    fout.flush();
    fout.close();
}

// ==== PGRS FINAL RESULT =====
// Remaining Budget = 0.608469
// No. of Seed nodes : 34
// No. of Billboard slots allocated : 34
// Influence due to Billboards : 252.32
// Influence due to Seed Nodes : 551.426
// Total Influence : 806.588

// ===== PGRS FINAL RESULT =====
// Remaining Budget = 0.608469
// Budget allocated to BB : 306.392
// Budget allocated to SN : 1193

// Total execution time: 19.831 seconds