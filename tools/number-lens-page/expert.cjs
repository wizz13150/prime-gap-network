// Relecture pour des mathématiciens : sobre, exact, sans ton de leçon. Chaque ligne est [avant, après] et doit
// trouver son texte dans la page, sinon la génération s'arrête.
const PHRASES = [
 ["What would be surprising", "What would be significant"],
 ["What can mislead", "Confounders"],
 ["What you see", "What is plotted"],
 ["How to read this view</summary>", "Reading and caveats</summary>"],
 // Line-up
 ["One of these nine pictures comes from real primes. Find it better than one time in nine and the pattern is real.", "Line-up test: one picture from real primes among eight drawn from the null model; chance picks it one time in nine."],
 ["The real picture hidden among eight pictures of a null model: if the eye finds it, the pattern is real for that model.", "Line-up test: real primes among eight draws of a null model; picking them out repeatedly rejects that model."],
 ["Nine pictures drawn the same way: one from real primes from 1,000,000,000, eight from the null model. Click the one you think is real.", "Nine pictures drawn identically: one from the primes above 10⁹, eight from the null model. Select the real one."],
 ["Finding the real picture again and again: after 5 tries, 3 right is already rare for chance (one in nine each time).", "Repeated hits: under the null, 3 or more correct out of 5 has probability 0.012."],
 ["A lucky guess is easy: one try in nine is right by chance. Only a score over many line-ups means something.", "One line-up has level 1/9; only the binomial tail over all trials is evidence."],
 // Shapes
 ["Tickets with similar gap profiles sit close together. Cramér tickets show what one plain cloud looks like.", "Tickets with similar gap profiles lie close together (UMAP); Cramér tickets give the null cloud."],
 ["The map has no units and its axes mean nothing: only who is near whom counts.", "UMAP axes carry no units; only neighbourhoods are meaningful."],
 ["Groups and loops among the ticket profiles. Dots far from the diagonal last long.", "H₀ and H₁ of the ticket profiles: points far from the diagonal are persistent."],
 ["Small loops close to the diagonal come and go in any cloud of points: they are noise, and the Cramér worlds have as many.", "Short-lived classes near the diagonal appear in any point cloud; the Cramér worlds have as many."],
 ["Which first and last gaps real primes never combine with the middle one.", "Three consecutive gaps: the cells forbidden modulo 3, and the bias inside the allowed ones."],
 // Champions, records, scales
 ["The most common gap between consecutive primes, and when 6, 30 then 210 take the title.", "The most frequent gap between consecutive primes: 6, then 30 and 210 as Hardy–Littlewood predicts."],
 ["either would contradict the theory of prime pairs.", "either would contradict the Hardy–Littlewood k-tuple conjecture."],
 ["the change to 30 is a prediction that no computation can check.", "the change from 6 to 30, predicted near 1.7·10³⁵ (Odlyzko, Rubinstein and Wolf, 1999), is beyond any sieve."],
 ["A merit above 41.9: it would beat the largest merit known in mathematics.", "A merit above 41.94, the largest known (gap 8350, Gapcoin, 2017)."],
 ["a high merit is rare but not a record of mathematics unless it beats the known tables.", "a large merit is not a record unless it beats the published tables of prime gaps."],
 ["A point near or above the Cramér line: no known gap reaches it.", "A point near the Cramér line: above p = 7 no known gap reaches (ln p)²; the largest known ratio is 0.92."],
 // Models and residues
 ["A few hundred gaps make both models fit; the many moduli are corrected together; the composite interior is a heuristic, not a theorem.", "With a few hundred gaps the test has little power; all moduli are corrected together; the composite-interior model is a heuristic."],
 ["The largest gaps of each ticket on the current chain, against what chance gives.", "The largest gaps of each ticket, against the Gumbel laws of the Cramér and Granville models."],
 ["How far apart the large gaps of a ticket are, against points dropped at random.", "Spacing of the large gaps within a ticket, against a Poisson process."],
 ["The tickets in order, folded into rows. Change the fold to make a rhythm line up.", "Tickets in order, folded at a chosen width: a periodicity appears as a column or a diagonal."],
 // Titres de graphiques : un énoncé, pas une question
 ["<h3>Is it surprising?<", "<h3>Distance from chance<"],
 ["<h3>Two questions, two answers from chance</h3>","<h3>Multiples of 6 and mean length, against both models</h3>"],
 ["<h3>Do large gaps cluster?<","<h3>Spacing of neighbouring large gaps<"],
 ["<h3>Does a hundredth look like the next ones?<","<h3>Autocorrelation between hundredths<"],
 ["<h3>Does a prime remember the last digit of the one before?<","<h3>Residues of consecutive primes<"],
 ["<h3>Does a ticket come back to where it was?<","<h3>Recurrence of hundredth counts<"],
 ["<h3>Does the order matter?<","<h3>Merit sequence against shuffled orders<"],
 ["<h3>How rare?<","<h3>Rarity of each largest gap<"],
 ["<h3>Is there a hidden period?<","<h3>Periodogram of large-gap density<"],
 ["<h3>What follows a gap?<","<h3>Joint law of consecutive gaps<"],
 ["<h3>Which triplets never happen?<","<h3>Triples of consecutive gaps<"],
 ["plate(\"Who is the champion?\"","plate(\"Most frequent gap\""],
 ["plate(\"How far is the prediction?\"","plate(\"Sieve counts against the prediction\""],
 ["Is the most isolated ticket stranger than chance allows?","Most isolated ticket, against Cramér replicates"],
 // Une tuile commence par une majuscule, dans toutes les vues
 ["\"gap length\"]","\"Gap length\"]"],
 ["\"survivors of the small sieve\"]","\"Survivors of the small sieve\"]"],
 ["\"expected on average\"]","\"Expected on average\"]"],
 ["\"best merit\"]","\"Best merit\"]"],
 ["\"longest gap\"]","\"Longest gap\"]"],
 ["\"large gaps counted\"]","\"Large gaps counted\"]"],
 ["\"residues where a gap ends\"]","\"Residues where a gap ends\"]"],
 ["\"different start → end paths\"]","\"Different start → end paths\"]"],
 ["\"merit · gap / ln p\"]","\"Merit · gap / ln p\"]"],
 ["\"largest gap / (ln p)²\"]","\"Largest gap / (ln p)²\"]"],
 ["\"largest merit · gap / ln p\"]","\"Largest merit · gap / ln p\"]"],
 [": \"tickets on the chain\"]",": \"Tickets on the chain\"]"],
 // Phrases sous les figures
 ["every random world: Euler", "every random replicate: Euler"],
 ["reports · random worlds: ", "reports · random replicates: "],
 ["(seed and worlds)", "(seed and replicates)"],
 ["The blue marks are the hardest ones: no prime up to 13 divides them, so the sieve by 2…13 alone cannot rule them out.", "Blue marks: integers coprime to 30030, which the sieve by the primes up to 13 does not remove."],
 ["expect both models to fit them unless something is wrong.","with so few gaps, neither model is expected to be rejected."],
 ["\"No computer will ever check the change to 30: it is predicted near \"","\"The change to 30 is predicted near \""],
 ["Gap lengths · against Cramér coin flips","Gap lengths · against Cramér’s model"],
 ["Real primes above 3 never leave a gap of 1 or 3: Cramér\\u2019s coin flips do. The eye finds the real primes at once, so Cramér alone does not explain gap lengths.","After 3, real primes never leave a gap of 1 or 3; independent trials do. This parity constraint alone separates them: Cramér’s model does not explain gap lengths."],
 ["\"Which picture is real? Click it.\"","\"Select the picture drawn from real primes.\""],
 ["Every integer strictly between them is composite: that is what the report claims. ","Every integer strictly between p and q is composite. "],
 ["lines beyond it would be more than a rhythm.","an excess of diagonal lines over it indicates structure beyond the power spectrum."],
 ["Most travelled: ","Most frequent transitions: "],
 ["Do tickets gather in groups? (5th-neighbour distance, scale-free)","Clustering of tickets (5th-neighbour distance, scale-free)"],
];
// « world » est un terme maison : un tirage du modèle nul est un « replicate ». Seulement dans le texte affiché.
const WORLD = /(?<=[ ’>])(worlds?|Worlds)(?=[’.,;<"]| ["a-zA-Z0-9(“])/g;
module.exports = html => {
  for (const [before, after] of PHRASES) {
    if (!html.includes(before)) throw new Error("expert: introuvable: " + before);
    html = html.split(before).join(after);
  }
  return html.replace(WORLD, w => (w[0] === "W" ? "Replicate" : "replicate") + (w.endsWith("s") ? "s" : ""));
};
