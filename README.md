# Adagio

Adagio is a personal assistant with a memory, written from scratch in C. It is not a language model. It is built not on words but on experiences, and an experience is a record of what happened, when, with whom and how it is known.

The program is ready to talk in Polish and, to a lesser extent, in English. The memory is empty at first and is filled by what the user says. Adagio is made for one person, and the data stay on that person's computer, in plain text files.

## Experience

Facts, habits and conclusions come from experiences. Adagio works them out anew for every question and does not save them as experiences, so when one record is corrected, everything that followed from it changes at once.

With an answer Adagio tells how it knows it and how many times it was confirmed. When it does not know something, it says "I don't know". When two records contradict each other, it shows both, and the user decides.

```
> Rex is a dog
> Every dog likes walks
> Rex likes walks?

Probably yes: Rex likes walks.
It is only a conclusion. It follows from this:
- no. 1, user: Rex is a dog
- no. 2, user: Every dog likes walks
```

Adagio also remembers plans and begins to talk by itself, with at most one reminder and one question a day. It never deletes anything from the memory by itself. Only the user can correct or delete a record.

## Sources

- W. L. Galus and J. A. Starzyk, A Mathematical Model of Motivated Emotional Mind - Cognitive Embodied System, 2026. It describes an agent whose own needs and emotions drive what it learns and does.
  - https://arxiv.org/abs/2609.20437

- C. Moulin-Frier, T. Fischer, M. Petit et al., DAC-h3: A Proactive Robot Cognitive Architecture to Acquire and Express Knowledge About the World and the Self, 2017. It describes a robot that takes the initiative, keeps an autobiographical memory and tells the story of its own experience.
  - https://arxiv.org/abs/1706.03661

- L. Blum and M. Blum, A Theory of Consciousness from a Theoretical Computer Science Perspective: Insights from the Conscious Turing Machine, 2021. It defines a simple formal machine based on the global workspace theory of consciousness.
  - https://arxiv.org/abs/2107.13704

- Hu Keyi, Beyond the Black Box: A Cognitive Architecture for Explainable and Aligned AI, 2025. It proposes decisions that can be traced back to an auditable set of initial weights.
  - https://arxiv.org/abs/2512.03072

- R. Johansson, Machine Psychology: Integrating Operant Conditioning with the Non-Axiomatic Reasoning System for Advancing Artificial General Intelligence Research, 2024. It tests how a reasoning system learns from consequences when its knowledge and resources are insufficient.
  - https://arxiv.org/abs/2405.19498

- S. Brady, DriftScript: A Domain-Specific Language for Programming Non-Axiomatic Reasoning Agents, 2026. It presents a readable language, with a compiler in C99, for programming such reasoning agents.
  - https://arxiv.org/abs/2604.00043

- Ishant, Nested Episodic State Topology (NEST): A Graph-Theoretic Architecture of Cognitive States, 2026. It proposes representing concepts, episodes and beliefs as typed graphs.
  - https://arxiv.org/abs/2607.06055

- T. Kim, V. François-Lavet and M. Cochez, Temporal Knowledge-Graph Memory in a Partially Observable Environment, 2024. It compares a graph memory that records when facts were added and recalled with neural baselines.
  - https://arxiv.org/abs/2408.05861

- P. S. Rosenbloom, J. E. Laird, C. Lebiere et al., A Proposal for Extending the Common Model of Cognition to Emotion, 2024. It proposes how to add emotion to a general model of a humanlike mind.
  - https://arxiv.org/abs/2412.16231

- J. Laird, C. Lebiere, P. Rosenbloom and A. Stocco, A Proposal to Extend the Common Model of Cognition with Metacognition, 2025. It proposes how an agent can reason about its own abilities and processes.
  - https://arxiv.org/abs/2506.07807

- L. Da Costa, T. Parr, N. Sajid et al., Active inference on discrete state-spaces: a synthesis, 2020. It gives the mathematics of agents that perceive, plan, act and learn under one principle.
  - https://arxiv.org/abs/2001.07203

- D. Kleyko, D. A. Rachkovskij, E. Osipov and A. Rahimi, A Survey on Hyperdimensional Computing aka Vector Symbolic Architectures, Part II: Applications, Cognitive Models, and Challenges, 2021. It surveys computing with long vectors and its role in cognitive architectures.
  - https://arxiv.org/abs/2112.15424

- M. Ray and C. L. Dancy, Adapting A Vector-Symbolic Memory for Lisp ACT-R, 2025. It adapts a vector-based declarative memory to the ACT-R cognitive architecture.
  - https://arxiv.org/abs/2508.15630

- P. Van Eecke and K. Beuls, A Method for Learning Large-Scale Computational Construction Grammars from Semantically Annotated Corpora, 2026. It learns human-readable grammars from annotated English text, with the help of an external neural parser.
  - https://arxiv.org/abs/2603.12754

## Related work

- A. Horzyk, J. A. Starzyk and J. Graham, Integration of Semantic and Episodic Memories, 2017. It shows how a memory of facts and a memory of personal experiences improve each other.
  - https://doi.org/10.1109/TNNLS.2017.2728203

- J. A. Starzyk, M. Kowalik and A. Horzyk, Motivated Agent with Semantic Memory, 2023. It describes an agent that sets its own goals and reaches them more easily with a memory of what it knows about its environment.
  - https://doi.org/10.3233/FAIA230517

- P. Stokłosa, J. A. Starzyk and P. Raif, SSAKG 2.0: An Open-Source Package for Structural Associative Sequence Memory and Context-Based Retrieval, 2026. It presents a graph memory, with its critical operations in C, that rebuilds a whole sequence from a part of it.
  - https://arxiv.org/abs/2609.01849

- W. L. Galus and V. Veselov, From Semblions to Language in the Motivated Emotional Mind Model, 2026. It simulates how an agent links signs to experience and needs, and how well it accepts a correction.
  - https://arxiv.org/abs/2612.37634

- W. Duch, R. J. Oentaryo and M. Pasquier, Cognitive Architectures: Where do we go from here?, 2008. It surveys and criticizes the existing cognitive architectures and outlines future directions.
  - https://is.umk.pl/~duch/pubs/08-AGI.html

Adagio does not come from these works.<br>
The idea came about independently, and the code was written from scratch in C.

## Building

First build [Spatia-desktop](https://github.com/Spatia-AI/Spatia-desktop.git) as its instructions say.

```sh
git clone https://github.com/Spatia-AI/Adagio
```

```sh
make
make -C tools
make -C desktop
```

## License

GPL-3.0 (LICENSE) with a linking exception (LICENSE-EXCEPTION).

## Commits

The history is squashed into a single commit with each release, so the repository shows only one commit. Commits of contributors are kept in the history under their names.

---
> Copyright (c) 2024-2026 Spatia-AI
